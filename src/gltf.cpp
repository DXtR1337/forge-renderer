// SPDX-License-Identifier: MIT
#include "gltf.hpp"
#include "json.hpp"
#include <cstring>
#include <fstream>
#include <future>
#include <map>
#include <set>
#include <thread>

namespace forge {
namespace {
using film::Json;
using std::runtime_error;
using std::string;
namespace fs = std::filesystem;
using Bytes = std::vector<u8>;
using Quaternion = std::array<float, 4>; // x, y, z, w

// Candela and lux to the watts of Blender, whose exporter multiplies by the same number.
constexpr float lumens = 683;
constexpr size_t maxFile = size_t(1) << 30;

struct Affine {
    V x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, o{};
    V turn(V p) const { return x * p.x + y * p.y + z * p.z; }
    V operator()(V p) const { return turn(p) + o; }
    // Normals follow the cofactors, which also holds for uneven scales and mirrors.
    V normal(V n) const {
        const V a = cross(y, z), b = cross(z, x), c = cross(x, y);
        const V r = a * n.x + b * n.y + c * n.z;
        const float size = square(r);
        return size > 1e-30f ? r * ((dot(x, a) < 0 ? -1.f : 1.f) / std::sqrt(size)) : V{0, 0, 1};
    }
};
Affine operator*(const Affine& a, const Affine& b) {
    return {a.turn(b.x), a.turn(b.y), a.turn(b.z), a(b.o)};
}
Affine compose(V t, Quaternion q, V s) {
    const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!(n > 1e-12f))
        throw runtime_error("glTF rotation has no length");
    const float k = 2 / n, x = q[0], y = q[1], z = q[2], w = q[3];
    return {V{1 - k * (y * y + z * z), k * (x * y + z * w), k * (x * z - y * w)} * s.x,
            V{k * (x * y - z * w), 1 - k * (x * x + z * z), k * (y * z + x * w)} * s.y,
            V{k * (x * z + y * w), k * (y * z - x * w), 1 - k * (x * x + y * y)} * s.z, t};
}
// Y up to Z up.
const Affine upright{{1, 0, 0}, {0, 0, 1}, {0, -1, 0}, {}};

// Values over time. Before the first key and after the last one it holds still.
struct Track {
    enum Shape { Linear, Step, Cubic };
    std::vector<float> times, values;
    int width = 0;
    Shape shape = Linear;
    bool spin = false; // a rotation

    const float* key(size_t k) const {
        const size_t n = size_t(width);
        return &values[shape == Cubic ? (3 * k + 1) * n : k * n];
    }
    bool still() const {
        for (size_t k = 1; k < times.size(); ++k)
            for (int i = 0; i < width; ++i)
                if (key(k)[i] != key(0)[i])
                    return false;
        if (shape == Cubic && times.size() > 1)
            for (size_t k = 0; k < times.size(); ++k)
                for (int i = 0; i < width; ++i)
                    if (key(k)[i - width] != 0 || key(k)[i + width] != 0)
                        return false;
        return true;
    }
    void at(double time, float* out) const {
        const auto next = size_t(std::upper_bound(times.begin(), times.end(), time) - times.begin());
        const size_t a = next ? next - 1 : 0, b = std::min(next, times.size() - 1);
        const float *p = key(a), *q = key(b);
        if (a == b || shape == Step) {
            std::copy_n(p, width, out);
            return;
        }
        const double span = double(times[b]) - times[a];
        const float u = float((time - times[a]) / span);
        if (shape == Cubic) {
            const float u2 = u * u, u3 = u2 * u, d = float(span);
            const float *leave = p + width, *arrive = q - width;
            for (int i = 0; i < width; ++i)
                out[i] = (2 * u3 - 3 * u2 + 1) * p[i] + d * (u3 - 2 * u2 + u) * leave[i] +
                         (3 * u2 - 2 * u3) * q[i] + d * (u3 - u2) * arrive[i];
            return; // compose() takes a rotation of any length
        }
        float f = 1 - u, g = u;
        if (spin) {
            float c = p[0] * q[0] + p[1] * q[1] + p[2] * q[2] + p[3] * q[3];
            const float side = c < 0 ? -1.f : 1.f;
            c *= side;
            if (c < .9995f) {
                const float angle = std::acos(std::min(c, 1.f)), s = std::sin(angle);
                f = std::sin(f * angle) / s;
                g = std::sin(g * angle) / s;
            }
            g *= side;
        }
        for (int i = 0; i < width; ++i)
            out[i] = f * p[i] + g * q[i];
    }
};

struct Node {
    string name;
    int parent = -1, camera = -1, light = -1;
    V t{}, s{1, 1, 1};
    Quaternion q{{0, 0, 0, 1}};
    bool matrix = false;
    Affine rest;
    std::shared_ptr<const Track> move, turn, scale, weights;
    std::vector<float> morph;
    bool moves = false;  // itself or something above it
    bool staged = false; // a camera or a lamp hangs from it

    Affine local(double time) const {
        if (matrix)
            return rest;
        V p = t, k = s;
        Quaternion r = q;
        if (move)
            move->at(time, &p.x);
        if (turn)
            turn->at(time, r.data());
        if (scale)
            scale->at(time, &k.x);
        return compose(p, r, k);
    }
};
struct Skin {
    std::vector<int> joints;
    std::vector<Affine> bind;
};
struct Morph {
    std::vector<V> points, normals; // offsets. Empty: none
};
// One primitive with one material.
struct Shape {
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
    std::vector<Morph> morphs;
    int reach = 0; // bones per vertex, 0, 4 or 8
    std::vector<u32> joints;
    std::vector<float> weights;
};
struct Part {
    int node = 0, skin = -1;
    std::shared_ptr<const Shape> shape;
};
struct Lamp {
    enum Kind { Point, Spot, Sun };
    Kind kind = Point;
    int node = 0;
    V tint{1, 1, 1};
    float power = 0, inner = 1, outer = .70710678f, size = .05f;
    V right{}, up{}; // of a panel, in its own axes
    std::shared_ptr<const Track> tintTrack, powerTrack, innerTrack, outerTrack;
};
struct Lens {
    int node = -1;
    string name;
    float tall = .8f, aspect = 0; // angle in radians, width over height or 0 for the one of the picture
    float aperture = 0, focus = 0;
    int target = -1; // the node it is focused on
    std::shared_ptr<const Track> tallTrack, focusTrack;
};
// Everything a moment needs. Shared by the functions of a World, read only, so threads can work side by side.
struct Clip {
    std::vector<Node> nodes; // in file order
    std::vector<int> order;  // parents first
    std::vector<Skin> skins;
    std::vector<Part> moving;
    std::vector<Face> faces;
    size_t vertices = 0;
    std::vector<Lamp> lamps;
    Lens lens;
    Stage sky; // the part of the stage that stays
    V centre{};
    float radius = 1, pictureAspect = 1, watt = 1 / lumens;

    void locate(double time, bool all, std::vector<Affine>& world) const {
        world.resize(nodes.size());
        for (int i : order) {
            const auto& n = nodes[size_t(i)];
            if (all || n.staged)
                world[size_t(i)] = (n.parent < 0 ? upright : world[size_t(n.parent)]) * n.local(time);
        }
    }
    void stage(Stage& s, double time, const std::vector<Affine>& world) const {
        s = sky;
        s.rows[8].xyz.x = float(time);
        if (lens.node < 0) {
            // Nobody placed a camera: the whole model from the front, a little above.
            const float half = std::min(18.f / 40, 18.f / 40 / pictureAspect);
            const V from = unit({1.77f, -5.35f, 1.666f});
            s.camera(centre + from * (1.05f * radius / std::sin(std::atan(half))), centre, 40, 0);
        } else {
            const auto& w = world[size_t(lens.node)];
            float tall = lens.tall, focus = lens.focus;
            if (lens.tallTrack)
                lens.tallTrack->at(time, &tall);
            const V ahead = -unit(w.z), right = unit(cross(ahead, w.y)), up = cross(right, ahead);
            const float aspect = lens.aspect > 0 ? lens.aspect : pictureAspect;
            if (lens.focusTrack)
                lens.focusTrack->at(time, &focus);
            if (lens.target >= 0)
                focus = dot(world[size_t(lens.target)].o - w.o, ahead);
            if (!(focus > 0))
                focus = dot(centre - w.o, ahead);
            if (!(focus > 1e-3f * radius))
                focus = std::max(length(centre - w.o), 1e-3f * radius);
            s.rows[0] = {w.o, 18 / (aspect * std::tan(.5f * std::clamp(tall, 1e-4f, 3.1f)))};
            s.rows[1] = {right, focus};
            s.rows[2] = {up, lens.aperture};
            s.rows[3] = {ahead, 0};
        }
        for (const auto& l : lamps) {
            const auto& w = world[size_t(l.node)];
            // An object scaled to nothing takes its lamp along.
            const bool gone = !(square(w.x) > 1e-20f && square(w.z) > 1e-20f);
            const V x = gone ? V{1, 0, 0} : unit(w.x), z = gone ? V{0, 0, 1} : unit(w.z), y = cross(z, x);
            V tint = l.tint;
            float power = l.power, inner = l.inner, outer = l.outer;
            if (l.tintTrack)
                l.tintTrack->at(time, &tint.x);
            if (l.powerTrack)
                l.powerTrack->at(time, &power);
            power = gone ? 0.f : std::max(0.f, power * watt);
            if (l.innerTrack) {
                l.innerTrack->at(time, &inner);
                inner = std::cos(inner);
            }
            if (l.outerTrack) {
                l.outerTrack->at(time, &outer);
                outer = std::cos(outer);
            }
            const V right = x * l.right.x + y * l.right.y + z * l.right.z,
                    up = x * l.up.x + y * l.up.y + z * l.up.z;
            const bool panel = square(right) > 0 && square(up) > 0;
            if (l.kind == Lamp::Sun)
                s.light(z, tint, power, -l.size);
            else if (panel && l.kind == Lamp::Spot)
                s.panel(w.o, tint, power, right, dot(cross(right, up), z) > 0 ? -up : up);
            else
                s.light(w.o, tint, power, l.size, panel ? right : V{}, panel ? up : V{});
            if (l.kind == Lamp::Spot && !panel)
                s.spot(-z, std::max(inner, outer + 1e-4f), outer);
        }
    }
    // Vertices of one part at a moment, from `first` to `end`.
    void bend(const Part& part, const std::vector<Affine>& world, const std::vector<Affine>& bones,
              const std::vector<float>& mix, size_t first, size_t end, Vertex* out) const {
        const Shape& s = *part.shape;
        const Affine* place = &world[size_t(part.node)];
        for (size_t i = first; i < end; ++i) {
            Vertex v = s.vertices[i];
            for (size_t k = 0; k < mix.size(); ++k)
                if (mix[k] != 0) {
                    if (!s.morphs[k].points.empty())
                        v.p = v.p + s.morphs[k].points[i] * mix[k];
                    if (!s.morphs[k].normals.empty())
                        v.n = v.n + s.morphs[k].normals[i] * mix[k];
                }
            if (part.skin < 0) {
                v.p = (*place)(v.p);
                v.n = place->normal(v.n);
            } else {
                Affine sum{{}, {}, {}, {}};
                for (int k = 0; k < s.reach; ++k) {
                    const size_t j = i * size_t(s.reach) + size_t(k);
                    const float w = s.weights[j];
                    if (w == 0)
                        continue;
                    const Affine& b = bones[s.joints[j]];
                    sum.x = sum.x + b.x * w;
                    sum.y = sum.y + b.y * w;
                    sum.z = sum.z + b.z * w;
                    sum.o = sum.o + b.o * w;
                }
                v.p = sum(v.p);
                v.n = sum.normal(v.n);
            }
            out[i] = v;
        }
    }
    void bend(const Part& part, double time, const std::vector<Affine>& world, Vertex* out) const {
        const auto& node = nodes[size_t(part.node)];
        std::vector<float> mix = node.morph;
        mix.resize(part.shape->morphs.size());
        if (node.weights && !mix.empty())
            node.weights->at(time, mix.data());
        std::vector<Affine> bones;
        if (part.skin >= 0) {
            const auto& skin = skins[size_t(part.skin)];
            for (size_t j = 0; j < skin.joints.size(); ++j)
                bones.push_back(world[size_t(skin.joints[j])] * skin.bind[j]);
        }
        const size_t n = part.shape->vertices.size();
        const size_t most = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 4),
                     parts = std::min(most, n / 20000 + 1);
        std::vector<std::future<void>> others;
        for (size_t k = 1; k < parts; ++k)
            others.push_back(std::async(std::launch::async, [&, k] {
                bend(part, world, bones, mix, n * k / parts, n * (k + 1) / parts, out);
            }));
        bend(part, world, bones, mix, 0, n / parts, out);
        for (auto& o : others)
            o.get();
    }
    void pose(Pose& p, double time) const {
        std::vector<Affine> world;
        locate(time, true, world);
        stage(p.stage, time, world);
        p.moving.vertices.resize(vertices);
        p.moving.faces = faces;
        size_t at = 0;
        for (const auto& part : moving) {
            bend(part, time, world, p.moving.vertices.data() + at);
            at += part.shape->vertices.size();
        }
    }
};

Bytes slurp(const fs::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in)
        throw runtime_error("Cannot open " + file.u8string());
    const auto size = in.tellg();
    if (size < 0 || size_t(size) > maxFile)
        throw runtime_error(file.filename().u8string() + " exceeds 1 GiB");
    Bytes b(static_cast<size_t>(size));
    in.seekg(0);
    if (!b.empty() && !in.read(reinterpret_cast<char*>(b.data()), std::streamsize(b.size())))
        throw runtime_error("Cannot read " + file.u8string());
    return b;
}
u32 word(const Bytes& b, size_t at) {
    if (at + 4 > b.size())
        throw runtime_error("GLB ends early");
    u32 v;
    std::memcpy(&v, &b[at], 4);
    return v;
}
bool embedded(const string& uri) {
    return uri.compare(0, 5, "data:") == 0;
}
Bytes base64(const string& uri) {
    const auto comma = uri.find(',');
    if (comma == string::npos || uri.rfind(";base64", comma) == string::npos)
        throw runtime_error("glTF data must be base64");
    Bytes out;
    u32 bits = 0, have = 0;
    for (size_t i = comma + 1; i < uri.size() && uri[i] != '='; ++i) {
        const char c = uri[i];
        const int v = c >= 'A' && c <= 'Z'   ? c - 'A'
                      : c >= 'a' && c <= 'z' ? c - 'a' + 26
                      : c >= '0' && c <= '9' ? c - '0' + 52
                      : c == '+'             ? 62
                      : c == '/'             ? 63
                                             : -1;
        if (v < 0)
            throw runtime_error("Invalid base64 in glTF");
        bits = bits << 6 | u32(v);
        if ((have += 6) >= 8)
            out.push_back(u8(bits >> (have -= 8)));
    }
    return out;
}
// A file next to the scene or below it, never above.
fs::path beside(const fs::path& scene, const string& uri) {
    string name;
    for (size_t i = 0; i < uri.size(); ++i) {
        unsigned code = 0;
        if (uri[i] == '%' && i + 2 < uri.size() && std::isxdigit(u8(uri[i + 1])) &&
            std::isxdigit(u8(uri[i + 2]))) {
            code = unsigned(std::stoul(uri.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else
            code = u8(uri[i]);
        name += char(code);
    }
    const auto path = fs::u8path(name);
    bool safe =
        !name.empty() && name.find_first_of(string(":\\\0", 3)) == string::npos && !path.has_root_path();
    for (const auto& part : path)
        safe = safe && part != "..";
    if (!safe)
        throw runtime_error("glTF refers to " + name.substr(0, 80) + ". Its files must lie next to it");
    return scene.parent_path() / path;
}
// The document and the binary chunk of a GLB.
Json document(const fs::path& file, Bytes* chunk) {
    const Bytes b = slurp(file);
    string text;
    if (b.size() >= 4 && word(b, 0) == 0x46546c67u) {
        if (word(b, 4) != 2)
            throw runtime_error("Only glTF 2.0 can be read. This is GLB version " +
                                std::to_string(word(b, 4)));
        const size_t end = word(b, 8);
        if (end > b.size())
            throw runtime_error("GLB ends early");
        for (size_t at = 12; at + 8 <= end;) {
            const size_t n = word(b, at), kind = word(b, at + 4);
            if (n > end - at - 8)
                throw runtime_error("GLB ends early");
            const auto from = b.begin() + std::ptrdiff_t(at + 8), to = from + std::ptrdiff_t(n);
            if (kind == 0x4e4f534au && text.empty())
                text.assign(from, to);
            else if (kind == 0x004e4942u && chunk && chunk->empty())
                chunk->assign(from, to);
            at += 8 + n;
        }
    } else
        text.assign(b.begin(), b.end());
    if (text.empty())
        throw runtime_error("Not a glTF file");
    auto doc = Json::parse(text, 64);
    const string version = doc.has("asset") ? doc.at("asset").get("version", "") : "";
    if (version.compare(0, 2, "2.") != 0)
        throw runtime_error("Only glTF 2.0 can be read. This file says " +
                            (version.empty() ? "nothing" : version));
    return doc;
}

class Reader {
    const fs::path file;
    const GltfOptions& o;
    Json doc;
    std::vector<Bytes> buffers;
    std::set<string> told;
    std::shared_ptr<Clip> clip = std::make_shared<Clip>();
    World world;
    std::map<int, u32> materials;
    std::map<string, float> layers;
    std::map<int, Picture> pictures;
    size_t texels = 0;
    double seconds = 0;

    void note(const string& line) {
        if (o.notes && told.insert(line).second)
            o.notes->push_back(line);
    }
    // ---- the document
    static int index(const Json& j, const char* key, int none = -1) {
        return j.has(key) ? j.at(key).integer(key, 0, 1 << 30) : none;
    }
    size_t count(const char* list) const {
        if (!doc.has(list))
            return 0;
        if (doc.at(list).type != Json::List)
            throw runtime_error(string("glTF ") + list + " must be an array");
        return doc.at(list).list.size();
    }
    const Json& item(const char* list, int i) const {
        if (i < 0 || size_t(i) >= count(list))
            throw runtime_error("glTF has no " + string(list) + " number " + std::to_string(i));
        return doc.at(list).list[size_t(i)];
    }
    static float number(const Json& j, const char* key, float otherwise) {
        return j.has(key) ? float(j.at(key).real(key, -1e30, 1e30)) : otherwise;
    }
    template <size_t N> static bool numbers(const Json& j, const char* key, std::array<float, N>& out) {
        if (!j.has(key))
            return false;
        const auto& a = j.at(key).list;
        if (a.size() != N)
            throw runtime_error(string("glTF ") + key + " needs " + std::to_string(N) + " numbers");
        for (size_t i = 0; i < N; ++i)
            out[i] = float(a[i].real(key, -1e30, 1e30));
        return true;
    }
    static bool vector(const Json& j, const char* key, V& out) {
        std::array<float, 3> a;
        if (!numbers(j, key, a))
            return false;
        out = {a[0], a[1], a[2]};
        return true;
    }
    static const Json& extension(const Json& j, const char* name) {
        static const Json none;
        return j.has("extensions") && j.at("extensions").has(name) ? j.at("extensions").at(name) : none;
    }
    static const Json& ours(const Json& j) {
        static const Json none;
        return j.has("extras") && j.at("extras").has("forge") ? j.at("extras").at("forge") : none;
    }
    static string title(const Json& j, const char* what, int i) {
        const string name = j.has("name") && j.at("name").type == Json::Text ? j.at("name").str : "";
        return string(what) + " " + (name.empty() ? std::to_string(i) : "'" + name.substr(0, 80) + "'");
    }
    // ---- numbers in buffers
    struct View {
        const u8* data = nullptr;
        size_t size = 0, stride = 0;
    };
    View view(int i) const {
        const auto& v = item("bufferViews", i);
        for (auto name : {"EXT_meshopt_compression", "KHR_meshopt_compression"})
            if (!extension(v, name).fields.empty())
                throw runtime_error("This file is packed with " + string(name) +
                                    ". Export it without compression");
        const auto& b = buffers.at(size_t(v.at("buffer").integer("buffer", 0, int(buffers.size()) - 1)));
        const size_t at = size_t(index(v, "byteOffset", 0)), n = size_t(index(v, "byteLength", 0));
        if (at > b.size() || n > b.size() - at)
            throw runtime_error("glTF buffer view " + std::to_string(i) + " runs past its buffer");
        return {b.data() + at, n, size_t(index(v, "byteStride", 0))};
    }
    static size_t width(const string& type) {
        const std::map<string, size_t> widths{
            {"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
        const auto it = widths.find(type);
        if (it == widths.end())
            throw runtime_error("glTF accessor of type " + type.substr(0, 20) + " has no use here");
        return it->second;
    }
    static size_t bytesOf(int component) {
        switch (component) {
        case 5120:
        case 5121:
            return 1;
        case 5122:
        case 5123:
            return 2;
        case 5125:
        case 5126:
            return 4;
        }
        throw runtime_error("glTF accessor has an unknown component type " + std::to_string(component));
    }
    template <class T> static T load(const u8* p) {
        T v;
        std::memcpy(&v, p, sizeof(T));
        return v;
    }
    static double value(const u8* p, int component, bool normal) {
        switch (component) {
        case 5120:
            return normal ? std::max(load<std::int8_t>(p) / 127., -1.) : load<std::int8_t>(p);
        case 5121:
            return normal ? *p / 255. : *p;
        case 5122:
            return normal ? std::max(load<std::int16_t>(p) / 32767., -1.) : load<std::int16_t>(p);
        case 5123:
            return normal ? load<std::uint16_t>(p) / 65535. : load<std::uint16_t>(p);
        case 5125:
            return load<u32>(p);
        default:
            return load<float>(p);
        }
    }
    // Any accessor as rows of T. `n` components are expected.
    template <class T> std::vector<T> read(int i, size_t n, const char* what) const {
        const auto& a = item("accessors", i);
        const size_t rows = size_t(index(a, "count", 0)), wide = width(a.at("type").text("type"));
        if (wide != n)
            throw runtime_error(string("glTF ") + what + " has " + std::to_string(wide) +
                                " components, not " + std::to_string(n));
        if (rows > 60000000)
            throw runtime_error("glTF accessor is too large");
        const int component = index(a, "componentType");
        const bool normal = a.has("normalized") && a.at("normalized").str == "true";
        const size_t one = bytesOf(component);
        std::vector<T> out(rows * n);
        auto fill = [&](const View& v, size_t at, size_t items, auto&& row) {
            const size_t stride = v.stride ? v.stride : one * n;
            if (items && (at > v.size || (items - 1) * stride + one * n > v.size - at))
                throw runtime_error("glTF accessor " + std::to_string(i) + " runs past its buffer");
            for (size_t k = 0; k < items; ++k)
                for (size_t c = 0; c < n; ++c) {
                    const double d = value(v.data + at + k * stride + c * one, component, normal);
                    if (!std::isfinite(d))
                        throw runtime_error(string("glTF ") + what + " holds a number that is not finite");
                    out[row(k) * n + c] = T(d);
                }
        };
        if (a.has("bufferView"))
            fill(view(index(a, "bufferView")), size_t(index(a, "byteOffset", 0)), rows,
                 [](size_t k) { return k; });
        if (a.has("sparse")) {
            const auto &s = a.at("sparse"), &places = s.at("indices"), &values = s.at("values");
            const size_t some = size_t(index(s, "count", 0));
            const View at = view(index(places, "bufferView"));
            const int kind = index(places, "componentType");
            const size_t from = size_t(index(places, "byteOffset", 0)), step = bytesOf(kind);
            if (some > rows || kind == 5126 || from > at.size || some * step > at.size - from)
                throw runtime_error("glTF sparse accessor " + std::to_string(i) + " is damaged");
            View dense = view(index(values, "bufferView"));
            dense.stride = 0;
            fill(dense, size_t(index(values, "byteOffset", 0)), some, [&](size_t k) {
                const size_t row = size_t(value(at.data + from + k * step, kind, false));
                if (row >= rows)
                    throw runtime_error("glTF sparse accessor " + std::to_string(i) + " is damaged");
                return row;
            });
        }
        return out;
    }
    std::vector<V> points(int i, const char* what) const {
        const auto f = read<float>(i, 3, what);
        std::vector<V> v(f.size() / 3);
        for (size_t k = 0; k < v.size(); ++k)
            v[k] = {f[3 * k], f[3 * k + 1], f[3 * k + 2]};
        return v;
    }

    // ---- nodes
    void nodes() {
        const size_t n = count("nodes");
        if (!n)
            throw runtime_error("This glTF file has no nodes");
        clip->nodes.resize(n);
        for (size_t i = 0; i < n; ++i) {
            const auto& j = item("nodes", int(i));
            Node& d = clip->nodes[i];
            d.name = j.get("name", "");
            std::array<float, 16> m;
            if (numbers(j, "matrix", m)) {
                d.matrix = true;
                d.rest = {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}, {m[12], m[13], m[14]}};
            }
            vector(j, "translation", d.t);
            vector(j, "scale", d.s);
            numbers(j, "rotation", d.q);
            d.camera = index(j, "camera");
            const auto& light = extension(j, "KHR_lights_punctual");
            if (light.has("light"))
                d.light = index(light, "light");
            if (!extension(j, "EXT_mesh_gpu_instancing").fields.empty())
                note(title(j, "Node", int(i)) + " is drawn once. EXT_mesh_gpu_instancing is not read");
            if (j.has("children"))
                for (const auto& c : j.at("children").list) {
                    const int k = c.integer("child", 0, int(n) - 1);
                    if (clip->nodes[size_t(k)].parent >= 0 || size_t(k) == i)
                        throw runtime_error("glTF node " + std::to_string(k) + " has two parents");
                    clip->nodes[size_t(k)].parent = int(i);
                }
        }
        // Parents first, from the roots of the scene.
        std::vector<int> open;
        if (count("scenes")) {
            const auto& scene = item("scenes", index(doc, "scene", 0));
            if (scene.has("nodes"))
                for (const auto& r : scene.at("nodes").list)
                    open.push_back(r.integer("root", 0, int(n) - 1));
            if (count("scenes") > 1)
                note("The file holds " + std::to_string(count("scenes")) +
                     " scenes. Only its default one is read");
        } else
            for (size_t i = 0; i < n; ++i)
                if (clip->nodes[i].parent < 0)
                    open.push_back(int(i));
        std::reverse(open.begin(), open.end());
        std::vector<char> seen(n);
        while (!open.empty()) {
            const int i = open.back();
            open.pop_back();
            if (seen[size_t(i)]++)
                throw runtime_error("glTF node " + std::to_string(i) + " appears twice in the scene");
            clip->order.push_back(i);
            const auto& j = item("nodes", i);
            if (j.has("children"))
                for (auto c = j.at("children").list.rbegin(); c != j.at("children").list.rend(); ++c)
                    open.push_back(c->integer("child", 0, int(n) - 1));
        }
    }
    bool inScene(int node) const {
        return std::find(clip->order.begin(), clip->order.end(), node) != clip->order.end();
    }

    // ---- animation
    std::shared_ptr<const Track> track(const Json& animation, const Json& channel, int width,
                                       bool spin = false) {
        const auto& samplers = animation.at("samplers").list;
        const auto& s =
            samplers.at(size_t(channel.at("sampler").integer("sampler", 0, int(samplers.size()) - 1)));
        auto t = std::make_shared<Track>();
        const string shape = s.get("interpolation", "LINEAR");
        t->shape = shape == "LINEAR" ? Track::Linear : shape == "STEP" ? Track::Step : Track::Cubic;
        if (t->shape == Track::Cubic && shape != "CUBICSPLINE")
            throw runtime_error("glTF knows no interpolation " + shape.substr(0, 40));
        t->times = read<float>(index(s, "input"), 1, "key times");
        t->spin = spin;
        t->width = width;
        const int output = index(s, "output");
        t->values =
            read<float>(output, Reader::width(item("accessors", output).at("type").text("type")), "keys");
        for (size_t k = 1; k < t->times.size(); ++k)
            if (!(t->times[k] > t->times[k - 1]))
                throw runtime_error("glTF key times must grow");
        const size_t rows = t->times.size() * (t->shape == Track::Cubic ? 3 : 1);
        if (!rows || t->values.size() != rows * size_t(width))
            throw runtime_error("glTF animation has " + std::to_string(t->times.size()) + " times for " +
                                std::to_string(t->values.size()) + " numbers");
        seconds = std::max(seconds, double(t->times.back()));
        return t;
    }
    size_t morphsOf(int node) const {
        const auto& j = item("nodes", node);
        if (!j.has("mesh"))
            return 0;
        const auto& prims = item("meshes", index(j, "mesh")).at("primitives").list;
        return prims.empty() || !prims[0].has("targets") ? 0 : prims[0].at("targets").list.size();
    }
    // Cameras and lamps come first, so that a pointer finds them.
    bool pointer(const string& path, const Json& animation, const Json& channel) {
        auto number = [&](const string& head, const string& tail) {
            if (path.compare(0, head.size(), head) != 0 || path.size() <= head.size() + tail.size() ||
                path.compare(path.size() - tail.size(), tail.size(), tail) != 0)
                return -1;
            const string mid = path.substr(head.size(), path.size() - head.size() - tail.size());
            return mid.find_first_not_of("0123456789") == string::npos && mid.size() < 8 ? std::stoi(mid)
                                                                                         : -1;
        };
        const int lens = number("/cameras/", "/perspective/yfov");
        if (lens >= 0) {
            if (clip->lens.node >= 0 && clip->nodes[size_t(clip->lens.node)].camera == lens)
                clip->lens.tallTrack = track(animation, channel, 1);
            return true;
        }
        const string lights = "/extensions/KHR_lights_punctual/lights/";
        for (auto [tail, field, wide] : {std::tuple{"/intensity", &Lamp::powerTrack, 1},
                                         {"/color", &Lamp::tintTrack, 3},
                                         {"/spot/innerConeAngle", &Lamp::innerTrack, 1},
                                         {"/spot/outerConeAngle", &Lamp::outerTrack, 1}}) {
            const int which = number(lights, tail);
            if (which < 0)
                continue;
            for (auto& l : clip->lamps)
                if (clip->nodes[size_t(l.node)].light == which)
                    l.*field = track(animation, channel, wide);
            return true;
        }
        return false;
    }
    void animate(GltfInfo* info) {
        std::set<std::pair<int, string>> taken;
        bool found = o.clip.empty();
        string known;
        for (size_t i = 0; i < count("animations"); ++i) {
            const auto& a = item("animations", int(i));
            const string name = a.get("name", "Animation " + std::to_string(i));
            known += (known.empty() ? "" : ", ") + name.substr(0, 60);
            if (info)
                info->clips.push_back(name);
            if (!o.clip.empty() && (name != o.clip || found))
                continue;
            found = true;
            bool late = false;
            for (const auto& c : a.at("channels").list) {
                const auto& target = c.at("target");
                const string path = target.at("path").text("path");
                if (path == "pointer") {
                    const string where = extension(target, "KHR_animation_pointer").get("pointer", "");
                    if (!pointer(where, a, c))
                        note("Animation '" + name + "' changes " + where.substr(0, 100) +
                             ", which Forge keeps still");
                    continue;
                }
                const int k = index(target, "node");
                if (k < 0)
                    continue; // the specification says to ignore it
                item("nodes", k);
                Node& n = clip->nodes[size_t(k)];
                if (!taken.insert({k, path}).second) {
                    late = true;
                    continue;
                }
                std::shared_ptr<const Track> t;
                if (path == "translation" || path == "scale")
                    t = track(a, c, 3);
                else if (path == "rotation")
                    t = track(a, c, 4, true);
                else if (path == "weights") {
                    if (const size_t m = morphsOf(k))
                        n.weights = track(a, c, int(m));
                    if (n.weights && n.weights->still()) {
                        n.morph.resize(size_t(n.weights->width));
                        n.weights->at(0, n.morph.data());
                        n.weights = nullptr;
                    }
                    continue;
                } else {
                    note("Animation '" + name + "' has a channel for " + path.substr(0, 40) +
                         ", which is not read");
                    continue;
                }
                if (n.matrix)
                    throw runtime_error(title(item("nodes", k), "Node", k) +
                                        " has a matrix and an animation. glTF allows one of them");
                // Exporters write keys for what never moves. That part of the scene can stay in place.
                if (t->still()) {
                    float v[4];
                    t->at(0, v);
                    if (path == "rotation")
                        n.q = {{v[0], v[1], v[2], v[3]}};
                    else
                        (path == "scale" ? n.s : n.t) = {v[0], v[1], v[2]};
                } else
                    (path == "rotation" ? n.turn : path == "scale" ? n.scale : n.move) = t;
            }
            if (late)
                note("Animation '" + name +
                     "' moves nodes that an earlier animation moves already. Play it with --clip");
        }
        if (!found)
            throw runtime_error("No animation '" + o.clip + "'. " +
                                (known.empty() ? "The file has none" : "The file has " + known));
        for (int i : clip->order) {
            Node& n = clip->nodes[size_t(i)];
            n.moves = n.move || n.turn || n.scale || (n.parent >= 0 && clip->nodes[size_t(n.parent)].moves);
        }
    }

    // ---- materials
    const Picture& picture(int image) {
        auto it = pictures.find(image);
        if (it != pictures.end())
            return it->second;
        const auto& j = item("images", image);
        Bytes data;
        if (j.has("bufferView")) {
            const View v = view(index(j, "bufferView"));
            data.assign(v.data, v.data + v.size);
        } else {
            const string& uri = j.at("uri").text("uri");
            data = embedded(uri) ? base64(uri) : slurp(beside(file, uri));
        }
        if (!o.decode)
            throw runtime_error("No decoder for the pictures of this file");
        Picture p;
        try {
            p = o.decode(data);
        } catch (const std::exception& e) {
            throw runtime_error("Cannot decode " + title(j, "image", image) + ". " + e.what());
        }
        if (p.width < 1 || p.height < 1 || p.rgba.size() != p.bytes())
            throw runtime_error("Cannot decode " + title(j, "image", image));
        return pictures.emplace(image, std::move(p)).first->second;
    }
    // A square texture with a power of two on each side. `paint` turns one filtered texel into the stored
    // one.
    template <class F> float layer(const string& key, int image, F paint) {
        const auto known = layers.find(key);
        if (known != layers.end())
            return known->second;
        const Picture& p = picture(image);
        const int longest = std::max(p.width, p.height);
        int bank = 0;
        while (bank < 5 && (128 << bank) * 3 < longest * 2)
            ++bank;
        const int side = 128 << bank;
        texels += size_t(side) * size_t(side) * 4;
        if (texels > maxFile || world.textures[size_t(bank)].size() >= 1024)
            throw runtime_error(
                "The pictures of this file need more than 1 GiB on the graphics card. Use smaller ones");
        std::vector<u8> out(size_t(side) * size_t(side) * 4);
        // The mean of the texels under a new one, or a blend of the four around it.
        auto reach = [side](int at, int size) {
            const float scale = float(size) / float(side), half = std::max(.5f * scale, .5f),
                        mid = (float(at) + .5f) * scale;
            return std::pair{mid - half, mid + half};
        };
        for (int y = 0; y < side; ++y) {
            const auto [top, low] = reach(y, p.height);
            for (int x = 0; x < side; ++x) {
                const auto [left, right] = reach(x, p.width);
                float sum[4]{}, all = 0;
                for (int j = int(std::floor(top)); float(j) < low; ++j)
                    for (int i = int(std::floor(left)); float(i) < right; ++i) {
                        const float share = (std::min(low, float(j + 1)) - std::max(top, float(j))) *
                                            (std::min(right, float(i + 1)) - std::max(left, float(i)));
                        const int a = ((i % p.width) + p.width) % p.width,
                                  b = ((j % p.height) + p.height) % p.height;
                        const u8* t = &p.rgba[4 * (size_t(b) * size_t(p.width) + size_t(a))];
                        for (int c = 0; c < 4; ++c)
                            sum[c] += share * float(t[c]);
                        all += share;
                    }
                for (float& s : sum)
                    s /= 255 * all;
                paint(sum);
                u8* t = &out[4 * (size_t(y) * size_t(side) + size_t(x))];
                for (int c = 0; c < 4; ++c)
                    t[c] = u8(std::clamp(sum[c], 0.f, 1.f) * 255 + .5f);
            }
        }
        auto& layersOf = world.textures[size_t(bank)];
        layersOf.push_back(std::move(out));
        return layers[key] = float(bank << 12 | int(layersOf.size() - 1));
    }
    // The picture of a texture, or -1.
    int imageOf(const Json& info, const string& owner) {
        if (!info.has("index"))
            return -1;
        const auto& t = item("textures", index(info, "index"));
        const auto& webp = extension(t, "EXT_texture_webp");
        const int image = t.has("source")      ? index(t, "source")
                          : webp.has("source") ? index(webp, "source")
                                               : -1;
        if (image < 0)
            note(owner + " has a picture in a format that is not read. Its plain colour is used");
        if (t.has("sampler")) {
            const auto& s = item("samplers", index(t, "sampler"));
            if (index(s, "wrapS", 10497) != 10497 || index(s, "wrapT", 10497) != 10497)
                note(owner + " asks for a picture that does not repeat. Forge repeats all of them");
        }
        return image;
    }
    struct Chart { // which UVs a material uses, and how it moves them
        int set = 0;
        std::array<float, 2> offset{}, scale{{1, 1}};
        float turn = 0;
        bool operator==(const Chart& c) const {
            return set == c.set && offset == c.offset && scale == c.scale && turn == c.turn;
        }
    };
    static Chart chart(const Json& info) {
        Chart c;
        c.set = index(info, "texCoord", 0);
        const auto& t = extension(info, "KHR_texture_transform");
        c.set = index(t, "texCoord", c.set);
        numbers(t, "offset", c.offset);
        numbers(t, "scale", c.scale);
        c.turn = number(t, "rotation", 0);
        return c;
    }
    std::map<int, Chart> charts;
    std::set<int> hidden; // materials nobody sees

    u32 material(int i) {
        const auto known = materials.find(i);
        if (known != materials.end())
            return known->second;
        static const Json plain = Json::object();
        const Json& j = i < 0 ? plain : item("materials", i);
        const string name = title(j, "Material", i);
        const Json& pbr = j.has("pbrMetallicRoughness") ? j.at("pbrMetallicRoughness") : plain;
        Material m;
        std::array<float, 4> base{{1, 1, 1, 1}};
        numbers(pbr, "baseColorFactor", base);
        const float metal = std::clamp(number(pbr, "metallicFactor", 1), 0.f, 1.f),
                    rough = std::clamp(number(pbr, "roughnessFactor", 1), 0.f, 1.f);
        m.base = {{base[0], base[1], base[2]}, metal};
        m.glow.w = rough;
        V glow{};
        vector(j, "emissiveFactor", glow);
        glow = glow * number(extension(j, "KHR_materials_emissive_strength"), "emissiveStrength", 1);
        m.glow.xyz = glow;

        std::vector<std::pair<string, Chart>> uses;
        const string mode = j.get("alphaMode", "OPAQUE");
        if (pbr.has("baseColorTexture")) {
            const auto& t = pbr.at("baseColorTexture");
            if (const int image = imageOf(t, name); image >= 0) {
                m.maps[0] = layer("base " + std::to_string(image), image, [](float*) {});
                uses.push_back({"colour", chart(t)});
            }
        }
        if (pbr.has("metallicRoughnessTexture")) {
            const auto& t = pbr.at("metallicRoughnessTexture");
            if (const int image = imageOf(t, name); image >= 0) {
                const bool shaded =
                    j.has("occlusionTexture") && imageOf(j.at("occlusionTexture"), name) == image;
                const string key = "surface " + std::to_string(image) + " " + std::to_string(metal) + " " +
                                   std::to_string(rough) + (shaded ? " shaded" : "");
                // Forge reads occlusion, roughness and metalness, with its own scale for the second one.
                m.maps[1] = layer(key, image, [=](float* c) {
                    if (!shaded)
                        c[0] = 1;
                    c[1] = (c[1] * rough - .044f) / .9f;
                    c[2] *= metal;
                });
                uses.push_back({"roughness", chart(t)});
            }
        } else if (j.has("occlusionTexture"))
            note(name + " has a picture of occlusion alone. Forge works occlusion out itself");
        if (j.has("normalTexture")) {
            const auto& t = j.at("normalTexture");
            if (const int image = imageOf(t, name); image >= 0) {
                m.maps[2] =
                    layer("normal " + std::to_string(image), image, [](float* c) { c[1] = 1 - c[1]; });
                m.normalScale = number(t, "scale", 1);
                uses.push_back({"normal", chart(t)});
            }
        }
        if (j.has("emissiveTexture") && square(glow) > 0) {
            const auto& t = j.at("emissiveTexture");
            if (const int image = imageOf(t, name); image >= 0) {
                const float most = std::max({glow.x, glow.y, glow.z});
                const V share = glow / most;
                const string key = "glow " + std::to_string(image) + " " + std::to_string(share.x) + " " +
                                   std::to_string(share.y) + " " + std::to_string(share.z);
                m.maps[3] = layer(key, image, [share](float* c) {
                    for (int k = 0; k < 3; ++k)
                        c[k] *= std::pow(share[k], 1 / 2.2f);
                });
                m.lightScale = most;
                m.glow.xyz = {};
                uses.push_back({"glow", chart(t)});
            }
        }
        if (!uses.empty()) {
            charts[i] = uses[0].second;
            for (const auto& use : uses)
                if (!(use.second == uses[0].second))
                    note(name + " places its pictures in different ways. All follow the one for " +
                         uses[0].first);
        }
        if (mode != "OPAQUE") {
            const bool blend = mode == "BLEND";
            const float cut = blend ? .5f : number(j, "alphaCutoff", .5f);
            if (m.maps[0] >= 0) {
                m.cutoff = std::max(.002f, cut / std::max(base[3], 1e-4f));
                if (blend)
                    note(name + " fades with its picture. Forge cuts it out at half of the way");
            } else if (blend ? base[3] < .02f : base[3] < cut)
                hidden.insert(i);
            else if (blend && base[3] < .95f) {
                m.kind = 3;
                m.base.w = 0;
                note(name + " is see-through. Forge draws a thin clear pane, without its colour");
            }
        }
        if (number(extension(j, "KHR_materials_transmission"), "transmissionFactor", 0) > .5f) {
            m.kind = 3;
            m.base.w = 0;
            note(name + " is glass. Forge draws a thin clear pane, without its colour and refraction");
        }
        if (j.has("extensions") && j.at("extensions").has("KHR_materials_unlit")) {
            m.kind = 1;
            m.glow.xyz = m.base.xyz;
            m.maps[3] = m.maps[0];
            if (m.maps[0] >= 0)
                m.glow.xyz = {};
        }
        if (world.materials.size() >= 8192)
            throw runtime_error("More than 8192 materials");
        world.materials.push_back(m);
        return materials[i] = u32(world.materials.size() - 1);
    }

    // ---- meshes
    std::vector<u32> triangles(const Json& p, size_t vertices) {
        std::vector<u32> list;
        if (p.has("indices"))
            list = read<u32>(index(p, "indices"), 1, "indices");
        else
            for (size_t i = 0; i < vertices; ++i)
                list.push_back(u32(i));
        for (u32 i : list)
            if (i >= vertices)
                throw runtime_error("glTF index points past the vertices");
        const int mode = index(p, "mode", 4);
        if (mode == 4) {
            list.resize(list.size() / 3 * 3);
            return list;
        }
        std::vector<u32> out;
        for (size_t i = 2; i < list.size(); ++i) {
            const bool odd = mode == 5 && i % 2;
            const u32 a = mode == 5 ? list[i - 2] : list[0];
            for (u32 v : {odd ? list[i - 1] : a, odd ? a : list[i - 1], list[i]})
                out.push_back(v);
        }
        return out;
    }
    std::shared_ptr<const Shape> shape(const Json& p, const string& owner) {
        const int mode = index(p, "mode", 4);
        if (mode < 4) {
            note(owner + " has " + (mode ? "lines" : "points") + ". Forge draws triangles only");
            return nullptr;
        }
        if (!extension(p, "KHR_draco_mesh_compression").fields.empty() &&
            !item("accessors", index(p.at("attributes"), "POSITION")).has("bufferView"))
            throw runtime_error(
                "This file is packed with KHR_draco_mesh_compression. Export it without compression");
        const auto& a = p.at("attributes");
        if (!a.has("POSITION"))
            return nullptr;
        const int paint = index(p, "material");
        const u32 slot = material(paint);
        if (hidden.count(paint))
            return nullptr;
        const auto at = points(index(a, "POSITION"), "positions");
        const size_t n = at.size();
        auto same = [&](size_t rows, const char* what) {
            if (rows != n)
                throw runtime_error(owner + " has " + std::to_string(rows) + " " + what + " for " +
                                    std::to_string(n) + " vertices");
        };
        auto s = std::make_shared<Shape>();
        s->vertices.resize(n);
        for (size_t i = 0; i < n; ++i)
            s->vertices[i].p = at[i];
        const bool smooth = a.has("NORMAL");
        if (smooth) {
            const auto normals = points(index(a, "NORMAL"), "normals");
            same(normals.size(), "normals");
            for (size_t i = 0; i < n; ++i)
                s->vertices[i].n = normals[i];
        }
        if (const auto c = charts.find(paint); c != charts.end()) {
            const Chart& way = c->second;
            const string set = "TEXCOORD_" + std::to_string(way.set);
            if (a.has(set)) {
                const auto uv = read<float>(index(a, set.c_str()), 2, "UVs");
                same(uv.size() / 2, "UVs");
                const float cosine = std::cos(way.turn), sine = std::sin(way.turn);
                for (size_t i = 0; i < n; ++i) {
                    const float x = uv[2 * i] * way.scale[0], y = uv[2 * i + 1] * way.scale[1];
                    s->vertices[i].u = cosine * x - sine * y + way.offset[0];
                    s->vertices[i].v = sine * x + cosine * y + way.offset[1];
                }
            } else
                note(owner + " has no " + set + " for the pictures of its material");
        }
        const auto list = triangles(p, n);
        // Colours of vertices become one colour per triangle, in the bits that Forge has for it.
        std::vector<V> dye;
        if (a.has("COLOR_0")) {
            const int colour = index(a, "COLOR_0");
            const size_t wide = width(item("accessors", colour).at("type").text("type"));
            const auto rows = read<float>(colour, wide, "colours");
            if (wide < 3)
                throw runtime_error(owner + " has colours without three channels");
            same(rows.size() / wide, "colours");
            for (size_t i = 0; i < n; ++i)
                dye.push_back({rows[wide * i], rows[wide * i + 1], rows[wide * i + 2]});
        }
        for (size_t i = 0; i + 2 < list.size(); i += 3) {
            const u32 x = list[i], y = list[i + 1], z = list[i + 2];
            if (x == y || y == z || z == x)
                continue;
            u32 tint = 0;
            if (!dye.empty()) {
                const V c = (dye[x] + dye[y] + dye[z]) / 3;
                for (int k = 0; k < 3; ++k)
                    tint |= u32(std::sqrt(std::clamp(c[k], 0.f, 1.f)) * 63 + .5f) << (6 * k);
                tint = tint == 0x3ffffu ? 0 : std::max(tint, 1u);
            }
            s->faces.push_back({x, y, z, slot | tint << 13});
        }
        if (p.has("targets"))
            for (const auto& t : p.at("targets").list) {
                Morph m;
                if (t.has("POSITION")) {
                    m.points = points(index(t, "POSITION"), "positions of a shape key");
                    same(m.points.size(), "positions of a shape key");
                }
                if (t.has("NORMAL") && smooth) {
                    m.normals = points(index(t, "NORMAL"), "normals of a shape key");
                    same(m.normals.size(), "normals of a shape key");
                }
                s->morphs.push_back(std::move(m));
            }
        if (a.has("JOINTS_0") && a.has("WEIGHTS_0")) {
            s->reach = a.has("JOINTS_1") && a.has("WEIGHTS_1") ? 8 : 4;
            if (a.has("JOINTS_2"))
                note(owner + " ties a vertex to more than eight bones. The eight first ones count");
            s->joints.resize(n * size_t(s->reach));
            s->weights.resize(n * size_t(s->reach));
            for (int k = 0; k < s->reach / 4; ++k) {
                const string number = std::to_string(k);
                const auto joints = read<u32>(index(a, ("JOINTS_" + number).c_str()), 4, "joints");
                const auto weights = read<float>(index(a, ("WEIGHTS_" + number).c_str()), 4, "weights");
                same(joints.size() / 4, "joints");
                same(weights.size() / 4, "weights");
                for (size_t i = 0; i < n; ++i)
                    for (size_t c = 0; c < 4; ++c) {
                        s->joints[i * size_t(s->reach) + size_t(k) * 4 + c] = joints[4 * i + c];
                        s->weights[i * size_t(s->reach) + size_t(k) * 4 + c] = weights[4 * i + c];
                    }
            }
            for (size_t i = 0; i < n; ++i) {
                float* w = &s->weights[i * size_t(s->reach)];
                float sum = 0;
                for (int k = 0; k < s->reach; ++k)
                    sum += w[k] = std::max(w[k], 0.f);
                if (sum > 0)
                    for (int k = 0; k < s->reach; ++k)
                        w[k] /= sum;
                else
                    w[0] = 1;
            }
        }
        if (!smooth)
            facet(*s);
        return s;
    }
    // Without normals every triangle is flat, so it needs corners of its own.
    static void facet(Shape& s) {
        Shape f;
        f.reach = s.reach;
        f.morphs.resize(s.morphs.size());
        for (const auto& face : s.faces) {
            const V a = s.vertices[face.a].p, n = cross(s.vertices[face.b].p - a, s.vertices[face.c].p - a);
            const u32 first = u32(f.vertices.size());
            for (u32 i : {face.a, face.b, face.c}) {
                f.vertices.push_back(s.vertices[i]);
                f.vertices.back().n = square(n) > 1e-30f ? n / length(n) : V{0, 0, 1};
                for (size_t m = 0; m < s.morphs.size(); ++m)
                    if (!s.morphs[m].points.empty())
                        f.morphs[m].points.push_back(s.morphs[m].points[i]);
                for (size_t k = 0; k < size_t(s.reach); ++k) {
                    f.joints.push_back(s.joints[i * size_t(s.reach) + k]);
                    f.weights.push_back(s.weights[i * size_t(s.reach) + k]);
                }
            }
            f.faces.push_back({first, first + 1, first + 2, face.m});
        }
        s = std::move(f);
    }
    void skins() {
        for (size_t i = 0; i < count("skins"); ++i) {
            const auto& j = item("skins", int(i));
            Skin s;
            for (const auto& k : j.at("joints").list)
                s.joints.push_back(k.integer("joint", 0, int(clip->nodes.size()) - 1));
            s.bind.resize(s.joints.size());
            if (j.has("inverseBindMatrices")) {
                const auto m = read<float>(index(j, "inverseBindMatrices"), 16, "bind matrices");
                if (m.size() < 16 * s.bind.size())
                    throw runtime_error(title(j, "Skin", int(i)) + " has too few bind matrices");
                for (size_t k = 0; k < s.bind.size(); ++k) {
                    const float* a = &m[16 * k];
                    s.bind[k] = {
                        {a[0], a[1], a[2]}, {a[4], a[5], a[6]}, {a[8], a[9], a[10]}, {a[12], a[13], a[14]}};
                }
            }
            clip->skins.push_back(std::move(s));
        }
    }
    void meshes() {
        std::vector<Affine> rest;
        clip->locate(0, true, rest);
        std::map<int, std::vector<std::shared_ptr<const Shape>>> shapes;
        size_t vertices = 0, faces = 0;
        for (int i : clip->order) {
            const auto& j = item("nodes", i);
            if (!j.has("mesh"))
                continue;
            Node& node = clip->nodes[size_t(i)];
            const int k = index(j, "mesh");
            const auto& mesh = item("meshes", k);
            if (!shapes.count(k)) {
                auto& all = shapes[k];
                for (const auto& p : mesh.at("primitives").list)
                    if (auto s = shape(p, title(mesh, "Mesh", k)))
                        all.push_back(std::move(s));
            }
            if (node.morph.empty())
                for (const Json* from : {&j, &mesh})
                    if (from->has("weights") && node.morph.empty())
                        for (const auto& w : from->at("weights").list)
                            node.morph.push_back(float(w.real("weight", -1e6, 1e6)));
            for (const auto& s : shapes.at(k)) {
                Part part{i, s->reach ? index(j, "skin") : -1, s};
                bool moves = node.moves || (node.weights && !s->morphs.empty());
                if (part.skin >= 0) {
                    if (size_t(part.skin) >= clip->skins.size())
                        throw runtime_error("glTF has no skin number " + std::to_string(part.skin));
                    const auto& joints = clip->skins[size_t(part.skin)].joints;
                    for (u32 b : s->joints)
                        if (b >= joints.size())
                            throw runtime_error(title(mesh, "Mesh", k) +
                                                " is tied to a bone that is not there");
                    moves = node.weights && !s->morphs.empty();
                    for (int b : joints) {
                        if (!inScene(b))
                            throw runtime_error("A bone of " + title(mesh, "Mesh", k) +
                                                " is outside of the scene");
                        moves = moves || clip->nodes[size_t(b)].moves;
                    }
                }
                vertices += s->vertices.size();
                faces += s->faces.size();
                if (vertices > 20000000 || faces > 16000000)
                    throw runtime_error(
                        "The scene has more than 20 million vertices or 16 million triangles");
                Mesh& still = world.fixed;
                const u32 first = u32(moves ? clip->vertices : still.vertices.size());
                for (Face f : s->faces)
                    (moves ? clip->faces : still.faces)
                        .push_back({f.a + first, f.b + first, f.c + first, f.m});
                if (moves) {
                    clip->vertices += s->vertices.size();
                    clip->moving.push_back(std::move(part));
                } else {
                    still.vertices.resize(first + s->vertices.size());
                    clip->bend(part, 0, rest, &still.vertices[first]);
                }
            }
        }
        if (world.fixed.faces.empty() && clip->faces.empty())
            throw runtime_error("This file has no triangles to draw");
    }

    // ---- camera, lamps and sky
    void lens(GltfInfo* info) {
        string known;
        bool flat = false;
        for (int i : clip->order) {
            const Node& n = clip->nodes[size_t(i)];
            if (n.camera < 0)
                continue;
            const auto& c = item("cameras", n.camera);
            const string own = c.get("name", ""), name = n.name.empty() ? own : n.name;
            const bool asked = !o.camera.empty() && (n.name == o.camera || own == o.camera);
            if (info)
                info->cameras.push_back(name);
            known += (known.empty() ? "" : ", ") + name.substr(0, 60);
            if (clip->lens.node >= 0 || (!o.camera.empty() && !asked))
                continue;
            if (c.at("type").text("type") != "perspective") {
                if (asked)
                    throw runtime_error("Camera '" + name + "' has no perspective. Forge needs one");
                flat = true;
                continue;
            }
            Lens& l = clip->lens;
            const auto& p = c.at("perspective");
            l.node = i;
            l.name = name;
            l.tall = float(p.at("yfov").real("yfov", 1e-4, 3.14159));
            l.aspect = number(p, "aspectRatio", 0);
            const auto& more = ours(c);
            l.aperture = std::max(0.f, number(more, "aperture_radius", 0));
            l.focus = number(more, "focus", 0);
            const string target = more.get("focus_on", "");
            for (size_t k = 0; k < clip->nodes.size() && !target.empty(); ++k)
                if (clip->nodes[k].name == target && inScene(int(k)))
                    l.target = int(k);
            if (more.has("focus_keys")) {
                auto t = std::make_shared<Track>();
                t->width = 1;
                for (const auto& key : more.at("focus_keys").list) {
                    if (key.list.size() != 2)
                        throw runtime_error("focus_keys needs pairs of a time and a distance");
                    t->times.push_back(float(key.list[0].real("time", 0, 1e6)));
                    t->values.push_back(float(key.list[1].real("distance", 0, 1e7)));
                }
                if (!t->times.empty())
                    l.focusTrack = t;
            }
        }
        if (clip->lens.node < 0 && !o.camera.empty())
            throw runtime_error("No camera '" + o.camera + "'. " +
                                (known.empty() ? "The file has none" : "The file has " + known));
        if (clip->lens.node < 0)
            note(flat ? "The camera has no perspective, so Forge looks at the whole model from the front"
                      : "The file has no camera, so Forge looks at the whole model from the front");
    }
    void lamps(GltfInfo* info) {
        const auto& lights = extension(doc, "KHR_lights_punctual");
        // Forge writes its own units into a GLB.
        if (doc.at("asset").get("generator", "") == "Forge")
            clip->watt = 1;
        for (int i : clip->order) {
            const Node& n = clip->nodes[size_t(i)];
            if (n.light < 0)
                continue;
            if (!lights.has("lights") || size_t(n.light) >= lights.at("lights").list.size())
                throw runtime_error("glTF has no light number " + std::to_string(n.light));
            const auto& j = lights.at("lights").list[size_t(n.light)];
            const string kind = j.at("type").text("type");
            Lamp l;
            l.node = i;
            l.kind = kind == "point" ? Lamp::Point : kind == "spot" ? Lamp::Spot : Lamp::Sun;
            if (l.kind == Lamp::Sun && kind != "directional")
                throw runtime_error(title(j, "Light", n.light) + " is of an unknown type " +
                                    kind.substr(0, 40));
            vector(j, "color", l.tint);
            l.power = number(j, "intensity", 1);
            if (j.has("spot")) {
                l.inner = std::cos(number(j.at("spot"), "innerConeAngle", 0));
                l.outer = std::cos(number(j.at("spot"), "outerConeAngle", .25f * pi));
            }
            if (j.has("range"))
                note(title(j, "Light", n.light) +
                     " ends at a distance. Forge lets light fade without an end");
            static const Json none = Json::object();
            const auto& more = j.has("extras") && j.at("extras").type == Json::Object ? j.at("extras") : none;
            l.size = l.kind == Lamp::Sun ? .0046f : .05f;
            if (more.has("radius"))
                l.size = std::max(1e-5f, std::abs(number(more, "radius", 0)));
            vector(more, "axisU", l.right);
            vector(more, "axisV", l.up);
            clip->lamps.push_back(l);
        }
        if (clip->lamps.size() > 32)
            throw runtime_error("The scene has " + std::to_string(clip->lamps.size()) +
                                " lamps. Forge takes 32");
        if (info)
            info->lights = int(clip->lamps.empty() ? 3 : clip->lamps.size());
    }
    void sky() {
        std::vector<Affine> places;
        clip->locate(0, true, places);
        V lo{1e30f, 1e30f, 1e30f}, hi = -lo;
        auto cover = [&](const std::vector<Vertex>& v) {
            for (const auto& q : v) {
                lo = smaller(lo, q.p);
                hi = larger(hi, q.p);
            }
        };
        // What moves says more about the subject than the ground it stands on.
        for (const auto& part : clip->moving) {
            std::vector<Vertex> v(part.shape->vertices.size());
            clip->bend(part, 0, places, v.data());
            cover(v);
        }
        if (clip->moving.empty() || clip->lens.node < 0)
            cover(world.fixed.vertices);
        clip->centre = (lo + hi) * .5f;
        clip->radius = std::max(.5f * length(hi - lo), 1e-6f);
        clip->pictureAspect = o.aspect;

        Stage& s = clip->sky;
        s = Stage{};
        V zenith{.051f, .051f, .051f}, horizon = zenith, ground = zenith;
        static const Json none = Json::object();
        const Json& scene = count("scenes") ? ours(item("scenes", index(doc, "scene", 0))) : none;
        if (scene.has("sky")) {
            const auto& c = scene.at("sky");
            if (!vector(c, "zenith", zenith) || !vector(c, "horizon", horizon) ||
                !vector(c, "ground", ground))
                throw runtime_error("The sky needs zenith, horizon and ground");
        }
        s.rows[4] = {zenith, std::clamp(number(scene, "mist", 0), 0.f, 10.f)};
        s.rows[5] = {horizon, 1};
        s.rows[6] = {ground / .58f, 0}; // the tracer dims it by this much below the horizon
        if (s.rows[4].w > 0 && scene.has("mist_color"))
            vector(scene, "mist_color", s.rows[6].xyz);
        if (s.rows[4].w > 0) // the tracer dims it by this much along the horizon
            s.rows[6].xyz = s.rows[6].xyz / .89f;
        s.rows[7] = {{0, 1, std::exp2(number(scene, "exposure", 0))},
                     std::max(0.f, number(scene, "bloom", .06f))};
        s.rows[8] = {{0, 8, 0}, 0};
        // Light of more bounces than the tracer follows.
        s.rows[9] = {(zenith + horizon) * .1f, 0};
        s.rows[10] = {ground * .2f, 0};
        if (!clip->lamps.empty())
            return;
        if (scene.has("sky"))
            return; // somebody chose to light it this way
        note("The file has no lamps, so Forge puts three around the model");
        const V c = clip->centre;
        const float r = clip->radius, r2 = r * r;
        s.rows[4].xyz = {.084f, .17f, .33f};
        s.rows[5].xyz = {.104f, .145f, .207f};
        s.rows[6].xyz = {.104f, .131f, .19f};
        s.rows[9].xyz = {.127f, .157f, .227f};
        s.rows[10].xyz = {.039f, .034f, .031f};
        s.softbox(c + V{-2, -2.6f, 3.2f} * r, c, {1, .9f, .8f}, 34 * r2, 2.4f * r, 1.4f * r);
        s.softbox(c + V{1.2f, 3.4f, 1.8f} * r, c, {.3f, .7f, 1}, 30 * r2, 1.4f * r, 2.4f * r);
        s.softbox(c + V{3.4f, -2, .6f} * r, c, {1, .7f, .45f}, 9 * r2, .8f * r, 3 * r);
    }
    void refuse() {
        const std::set<string> read{"KHR_lights_punctual",   "KHR_materials_emissive_strength",
                                    "KHR_materials_unlit",   "KHR_materials_transmission",
                                    "KHR_texture_transform", "KHR_mesh_quantization",
                                    "KHR_animation_pointer", "EXT_texture_webp"};
        if (doc.has("extensionsRequired"))
            for (const auto& e : doc.at("extensionsRequired").list)
                if (!read.count(e.text("extension")))
                    throw runtime_error(
                        "This file needs " + e.str.substr(0, 80) + ", which Forge does not read" +
                        (e.str.find("compression") != string::npos ? ". Export it without compression" : ""));
        if (doc.has("extensionsUsed"))
            for (const auto& e : doc.at("extensionsUsed").list)
                if (!read.count(e.text("extension")) && e.str != "EXT_mesh_gpu_instancing")
                    note(e.str.substr(0, 80) + " is not read. The rest of its objects is");
    }

  public:
    Reader(const fs::path& path, const GltfOptions& options) : file(path), o(options) {
        Bytes chunk;
        doc = document(file, &chunk);
        for (size_t i = 0; i < count("buffers"); ++i) {
            const auto& b = item("buffers", int(i));
            if (b.has("uri")) {
                const string& uri = b.at("uri").text("uri");
                buffers.push_back(embedded(uri) ? base64(uri) : slurp(beside(file, uri)));
            } else
                buffers.push_back(i ? Bytes{} : std::move(chunk));
        }
    }
    World read(GltfInfo* info) {
        refuse();
        nodes();
        lens(info);
        lamps(info);
        animate(info);
        for (const auto& l : clip->lamps)
            stage(l.node);
        stage(clip->lens.node);
        stage(clip->lens.target);
        skins();
        meshes();
        sky();
        pictures.clear();
        if (info)
            info->seconds = seconds;
        world.stage = [c = std::shared_ptr<const Clip>(clip)](Stage& s, double time) {
            std::vector<Affine> places;
            c->locate(time, false, places);
            c->stage(s, time, places);
        };
        world.animate = [c = std::shared_ptr<const Clip>(clip)](Pose& p, double time) { c->pose(p, time); };
        return std::move(world);
    }

  private:
    void stage(int node) {
        for (; node >= 0; node = clip->nodes[size_t(node)].parent)
            clip->nodes[size_t(node)].staged = true;
    }
};
} // namespace

World readGltf(const fs::path& file, const GltfOptions& options, GltfInfo* info) {
    try {
        return Reader(file, options).read(info);
    } catch (const std::exception& e) {
        throw runtime_error(file.filename().u8string() + ": " + e.what());
    }
}
std::vector<fs::path> gltfFiles(const fs::path& file) {
    std::vector<fs::path> all{file};
    const Json doc = document(file, nullptr);
    for (auto list : {"buffers", "images"})
        if (doc.has(list))
            for (const auto& j : doc.at(list).list)
                if (j.has("uri") && !embedded(j.at("uri").text("uri")))
                    all.push_back(beside(file, j.at("uri").str));
    return all;
}
} // namespace forge
