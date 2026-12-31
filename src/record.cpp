// SPDX-License-Identifier: MIT
#include "record.hpp"
#include "json.hpp"
#include "print.hpp"
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <istream>
#include <mutex>
#include <ostream>
#include <random>
#include <set>
#include <thread>
#include <unordered_map>

// Reader of recorded scenes. The keys are those of the format, which has Polish names. docs/record.md
// translates the ones that matter.
namespace forge {
namespace fs = std::filesystem;
using film::Json;
using std::runtime_error;
using std::string;
namespace {
// Even numbers from 0 to 1, the same ones NumPy's RandomState(seed) draws.
struct Numbers {
    std::mt19937 bits;
    explicit Numbers(unsigned seed) : bits(seed) {}
    double operator()() {
        const double high = double(bits() >> 5), low = double(bits() >> 6);
        return (high * 67108864 + low) / 9007199254740992.;
    }
};
constexpr int fieldsPerFigure = 64, layersPerFigure = 8, block = fieldsPerFigure + layersPerFigure;

template <class T> struct View {
    const T* data = nullptr;
    size_t count = 0;
    std::vector<size_t> shape;
    const T& operator[](size_t i) const { return data[i]; }
    explicit operator bool() const { return data != nullptr; }
};
template <class T> struct Name;
template <> struct Name<float> {
    static constexpr const char* text = "float32";
};
template <> struct Name<u8> {
    static constexpr const char* text = "uint8";
};
template <> struct Name<std::int8_t> {
    static constexpr const char* text = "int8";
};
template <> struct Name<std::int16_t> {
    static constexpr const char* text = "int16";
};
template <> struct Name<std::uint16_t> {
    static constexpr const char* text = "uint16";
};
template <> struct Name<u32> {
    static constexpr const char* text = "uint32";
};

string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw runtime_error("Cannot open " + path.u8string());
    in.seekg(0, std::ios::end);
    string text(size_t(in.tellg()), 0);
    in.seekg(0);
    in.read(text.data(), std::streamsize(text.size()));
    if (!in)
        throw runtime_error("Cannot read " + path.u8string());
    return text;
}
double number(const Json& j, const char* what) {
    return j.real(what, -1e30, 1e30);
}
float real(const Json& j, const char* key) {
    return float(number(j.at(key), key));
}
float real(const Json& j, const char* key, float fallback) {
    return j.has(key) && j.at(key).type != Json::Null ? real(j, key) : fallback;
}
bool truth(const Json& j, const char* key, bool fallback) {
    return j.has(key) ? j.at(key).type == Json::Bool ? j.at(key).str == "true" : j.at(key).type != Json::Null
                      : fallback;
}
const std::vector<Json>& list(const Json& j, const char* what, size_t least = 0) {
    if (j.type != Json::List || j.list.size() < least)
        throw runtime_error(string(what) + " must be a list");
    return j.list;
}
V vec(const Json& j, const char* what) {
    const auto& l = list(j, what, 3);
    return {float(number(l[0], what)), float(number(l[1], what)), float(number(l[2], what))};
}
// Colours come as #rrggbb or as three numbers up to one.
V color(const Json& j, const char* what) {
    if (j.type != Json::Text)
        return vec(j, what);
    if (j.str.size() != 7 || j.str[0] != '#' ||
        j.str.find_first_not_of("0123456789abcdefABCDEF", 1) != string::npos)
        throw runtime_error(string(what) + " must look like #rrggbb");
    const unsigned n = unsigned(std::stoul(j.str.substr(1), nullptr, 16));
    return V{float(n >> 16), float(n >> 8 & 255), float(n & 255)} / 255;
}
float smooth(float low, float high, float x) {
    const float t = std::clamp((x - low) / (high - low), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
V blend(V a, V b, float t) {
    return a * (1 - t) + b * t;
}
V times(V a, V b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

float square_(float x) {
    return x * x;
}
// Rows of a rotation, possibly scaled, and a place.
struct Place {
    V x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, at{};
    V turn(V p) const { return {dot(x, p), dot(y, p), dot(z, p)}; }
    V operator()(V p) const { return turn(p) + at; }
    Place inverse() const {
        const V a{x.x, y.x, z.x}, b{x.y, y.y, z.y}, c{x.z, y.z, z.z}; // columns
        const float d = dot(a, cross(b, c));
        if (!(std::abs(d) > 1e-12f))
            throw runtime_error("A recorded matrix has no inverse");
        Place r;
        r.x = cross(b, c) / d;
        r.y = cross(c, a) / d;
        r.z = cross(a, b) / d;
        r.at = -r.turn(at);
        return r;
    }
    V normal(V n) const { // by the transposed inverse, without its scale
        const V a = cross(y, z), b = cross(z, x), c = cross(x, y);
        const V r{dot(a, n), dot(b, n), dot(c, n)};
        const float l = length(r);
        return l > 1e-12f ? r / l : V{0, 0, 1};
    }
};
Place place(const Json& j, const char* what) { // four by four, row after row
    const auto& l = list(j, what, 12);
    float v[12];
    for (int i = 0; i < 12; ++i)
        v[i] = float(number(l[size_t(i)], what));
    return {{v[0], v[1], v[2]}, {v[4], v[5], v[6]}, {v[8], v[9], v[10]}, {v[3], v[7], v[11]}};
}

// One JSON file and the block of numbers next to it.
class Blob {
    string bytes;

  public:
    Json info;
    Blob() = default;
    Blob(const fs::path& json) : info(Json::parse(readFile(json), 64)) {
        bytes = readFile(fs::path(json).replace_extension(".bin"));
    }
    // Both in one file: the length of the JSON in four bytes, the JSON, zeros up to a multiple of 16, the
    // block.
    static Blob packed(const fs::path& path) {
        Blob b;
        const string all = readFile(path);
        u32 length = 0;
        if (all.size() >= 4)
            std::memcpy(&length, all.data(), 4);
        const size_t block = (size_t(length) + 4 + 15) / 16 * 16;
        if (all.size() < 4 || block > all.size())
            throw runtime_error("Truncated " + path.filename().u8string());
        b.info = Json::parse(all.substr(4, length), 64);
        b.bytes = all.substr(block);
        return b;
    }
    // The same two things out of a stream: "FRP1", the length of the JSON in four bytes, that of the block in
    // eight, the JSON, zeros up to a multiple of 16, the block. False at the end of the stream.
    static bool next(std::istream& in, Blob& b) {
        struct {
            char mark[4];
            u32 text;
            std::uint64_t block;
        } head;
        static_assert(sizeof head == 16);
        in.read(reinterpret_cast<char*>(&head), sizeof head);
        if (!in.gcount() && in.eof())
            return false;
        const size_t padded = (size_t(head.text) + 15) / 16 * 16;
        if (in.gcount() != sizeof head || std::memcmp(head.mark, "FRP1", 4) || head.text > 1u << 28 ||
            head.block > std::uint64_t(1) << 33)
            throw runtime_error("The stream of records is broken");
        string text(padded, '\0');
        b.bytes.resize(size_t(head.block));
        if (!in.read(text.data(), std::streamsize(padded)) ||
            !in.read(b.bytes.data(), std::streamsize(b.bytes.size())))
            throw runtime_error("The stream of records ends inside of a piece");
        text.resize(head.text);
        b.info = Json::parse(text, 64);
        return true;
    }
    bool has(const string& name) const { return info.at("spis").has(name); }
    template <class T> View<T> get(const string& name, std::initializer_list<int> shape) const {
        const auto& e = list(info.at("spis").at(name), "spis", 3);
        const double at = number(e[0], "spis");
        if (e[1].text("spis") != Name<T>::text)
            throw runtime_error(name + " must hold " + Name<T>::text);
        View<T> v;
        v.count = 1;
        for (const auto& n : list(e[2], "spis")) {
            v.shape.push_back(size_t(n.integer("spis", 0, 1 << 30)));
            if (v.shape.back() && v.count > (size_t(1) << 34) / v.shape.back())
                throw runtime_error(name + " is too large");
            v.count *= v.shape.back();
        }
        bool fits = v.shape.size() == shape.size();
        size_t i = 0;
        for (int n : shape)
            fits = fits && (n < 0 || v.shape[i++] == size_t(n) || (--i, false)), i += n < 0;
        if (!fits)
            throw runtime_error(name + " has an unexpected shape");
        if (at < 0 || at != std::floor(at) || size_t(at) % alignof(T) ||
            at + double(v.count * sizeof(T)) > double(bytes.size()))
            throw runtime_error(name + " lies outside of its file");
        v.data = reinterpret_cast<const T*>(bytes.data() + size_t(at));
        return v;
    }
};

// What never changes about a figure.
struct Actor {
    Blob file;
    std::vector<string> names;
    std::vector<int> group;
    View<float> rest, uv;
    View<u8> boneIds, boneWeights, face, head, hand, table, pairs;
    View<u32> triangles, weld, first; // first: one mesh vertex for every welded one
    std::vector<PicturePtr> layers;   // the table of fields painted by UV
    int boneCount = 0;

    explicit Actor(const fs::path& path) : Actor(Blob(path)) {}
    explicit Actor(Blob&& from) : file(std::move(from)) {
        const Json& j = file.info;
        for (const auto& n : list(j.at("pola"), "pola"))
            names.push_back(n.text("pola"));
        for (const auto& n : list(j.at("grupa"), "grupa"))
            group.push_back(n.integer("grupa", 0, 63));
        if (names.size() != fieldsPerFigure || group.size() != names.size())
            throw runtime_error("An actor needs 64 fields");
        rest = file.get<float>("spoczynek", {-1, 3});
        const int n = int(rest.shape[0]);
        boneIds = file.get<u8>("kosci_nr", {n, 4});
        boneWeights = file.get<u8>("kosci_waga", {n, 4});
        uv = file.get<float>("uv", {n, 2});
        weld = file.get<u32>("spaw", {n});
        triangles = file.get<u32>("trojkaty", {-1, 3});
        const int m = int(triangles.shape[0]);
        face = file.get<u8>("twarz", {m});
        head = file.get<u8>("glowa", {m});
        hand = file.get<u8>("dlon", {m});
        first = file.get<u32>("reprezentant", {-1});
        pairs = file.get<u8>("wagi_kresek", {64, 64});
        table = file.get<u8>("tablica", {-1, -1, -1});
        boneCount = int(list(j.at("kosci"), "kosci").size());
        for (size_t i = 0; i < triangles.count; ++i)
            if (triangles[i] >= u32(n))
                throw runtime_error("A triangle of an actor points past its vertices");
        for (size_t i = 0; i < weld.count; ++i)
            if (weld[i] >= first.count)
                throw runtime_error("A weld of an actor points past its vertices");
        for (size_t i = 0; i < first.count; ++i)
            if (first[i] >= u32(n))
                throw runtime_error("A welded vertex of an actor points past the mesh");
        for (size_t i = 0; i < boneIds.count; ++i)
            if (boneWeights[i] && boneIds[i] >= boneCount)
                throw runtime_error("A weight of an actor points past its bones");
        const size_t w = table.shape[2], h = table.shape[1];
        if (table.shape[0] > layersPerFigure || w < 4 || h < 4 || w > 8192 || h > 8192)
            throw runtime_error("Unexpected size of the table of fields");
        for (size_t l = 0; l < table.shape[0]; ++l) {
            auto p = std::make_shared<Picture>();
            p->width = int(w);
            p->height = int(h);
            p->rgba.assign(w * h * 4, 0);
            for (size_t i = 0; i < w * h; ++i)
                p->rgba[4 * i] = u8((table[l * w * h + i] & 63) + 1);
            layers.push_back(p);
        }
    }
    int field(const string& name) const {
        const auto it = std::find(names.begin(), names.end(), name);
        return it == names.end() ? -1 : int(it - names.begin());
    }
};
// Shapes on top of the bones, shared by a group of shots.
struct Shapes {
    Blob file;
    View<float> mean, normalMean;
    View<std::int8_t> basis, normalBasis;
    explicit Shapes(const fs::path& path) : file(path) {
        mean = file.get<float>("ksztalt_srednia", {-1, 4});
        const int n = int(mean.shape[0]);
        normalMean = file.get<float>("normalne_srednia", {n, 4});
        basis = file.get<std::int8_t>("ksztalt_baza", {-1, n, 4});
        normalBasis = file.get<std::int8_t>("normalne_baza", {-1, n, 4});
    }
};
struct Solid { // a prop: a closed mesh that only moves as a whole
    View<float> p, n;
    View<u32> t;
    View<u8> field;
};

struct Corner {
    Vertex v;
    InkMark m;
    float cut = 0;
};
Corner between(const Corner& a, const Corner& b, float t) {
    Corner c;
    c.v.p = blend(a.v.p, b.v.p, t);
    c.v.n = blend(a.v.n, b.v.n, t);
    c.v.u = a.v.u + (b.v.u - a.v.u) * t;
    c.v.v = a.v.v + (b.v.v - a.v.v) * t;
    c.m.rest = blend(a.m.rest, b.m.rest, t);
    auto part = [t](u32 x, u32 y) { return (float(x) + (float(y) - float(x)) * t) / 65535.f; };
    if (a.m.over && b.m.over)
        c.m.over = inkOver(part(a.m.over & 65535, b.m.over & 65535), part(a.m.over >> 16, b.m.over >> 16));
    return c;
}
// The part of a polygon where `cut` is above zero, or with `below` the rest of it.
std::vector<Corner> clip(const std::vector<Corner>& in, bool below) {
    std::vector<Corner> out;
    for (size_t i = 0; i < in.size(); ++i) {
        const Corner &a = in[i], &b = in[(i + 1) % in.size()];
        const float p = below ? -a.cut : a.cut, q = below ? -b.cut : b.cut;
        if (p >= 0)
            out.push_back(a);
        if ((p > 0 && q < 0) || (p < 0 && q > 0))
            out.push_back(between(a, b, p / (p - q)));
    }
    return out;
}
// Field of a table of paint at one place of the mesh.
int paintAt(const Picture& p, float u, float v) {
    const int x = std::clamp(int((u - std::floor(u)) * float(p.width)), 0, p.width - 1),
              y = std::clamp(int((v - std::floor(v)) * float(p.height)), 0, p.height - 1);
    return int(p.rgba[4 * (size_t(y) * size_t(p.width) + size_t(x))]) - 1;
}
struct Build {
    Mesh mesh;
    std::vector<InkMark> marks;
    std::vector<std::uint16_t> parts;
    std::vector<u32> numbers; // of the vertices on their thing, ~0 for those that a cut made
    int extra = 0;            // what the faces add to the number of their part
    u32 add(const Vertex& v, const InkMark& m, u32 number = ~0u) {
        mesh.vertices.push_back(v);
        marks.push_back(m);
        numbers.push_back(number);
        return u32(mesh.vertices.size() - 1);
    }
    void face(u32 a, u32 b, u32 c, int material, int part) {
        mesh.faces.push_back({a, b, c, u32(material)});
        parts.push_back(std::uint16_t(part | extra));
    }
    void fan(const std::vector<Corner>& p, int material, int part) {
        if (p.size() < 3)
            return;
        const u32 base = u32(mesh.vertices.size());
        for (const auto& c : p)
            add(c.v, c.m);
        for (u32 i = 2; i < u32(p.size()); ++i)
            face(base, base + i - 1, base + i, material, part);
    }
};
// Ears of a simple polygon, as triples of its corners.
std::vector<std::array<u32, 3>> ears(const std::vector<std::array<float, 2>>& p) {
    std::vector<std::array<u32, 3>> out;
    std::vector<u32> left(p.size());
    float area = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        const auto &a = p[i], &b = p[(i + 1) % p.size()];
        area += a[0] * b[1] - a[1] * b[0];
        left[i] = u32(i);
    }
    const float way = area < 0 ? -1.f : 1.f;
    auto turn = [&](u32 a, u32 b, u32 c) {
        return way * ((p[b][0] - p[a][0]) * (p[c][1] - p[a][1]) - (p[b][1] - p[a][1]) * (p[c][0] - p[a][0]));
    };
    while (left.size() >= 3) {
        bool found = false;
        for (size_t i = 0; i < left.size() && !found; ++i) {
            const size_t n = left.size();
            const u32 a = left[(i + n - 1) % n], b = left[i], c = left[(i + 1) % n];
            if (turn(a, b, c) <= 0)
                continue;
            bool empty = true;
            for (u32 k : left)
                empty = empty && (k == a || k == b || k == c || turn(a, b, k) < 0 || turn(b, c, k) < 0 ||
                                  turn(c, a, k) < 0);
            if (!empty)
                continue;
            out.push_back({a, b, c});
            left.erase(left.begin() + std::ptrdiff_t(i));
            found = true;
        }
        if (!found)
            break; // what remains is thinner than the rounding
    }
    return out;
}
struct Camera {
    V eye, right, up, ahead;
    float tangent = 1;            // of half the angle over the height
    std::array<float, 2> shift{}; // see InkPose
    float half = 540;             // of the height, when the shorter side of the frame has 1080 lines
    float perMetre(V p) const { return half / tangent / std::max(.05f, dot(p - eye, ahead)); }
};

// What the pieces of a film share: its actors, and the paintings that still hang in the set.
struct Gallery {
    struct Slot {
        std::mutex busy;
        std::weak_ptr<const Picture> picture;
        bool full = false; // nothing was left out of it
    };
    std::mutex mu;
    std::map<string, std::shared_ptr<Actor>> actors;
    std::map<string, std::shared_ptr<Slot>> slots;
    std::map<string, InkShapePtr> shapes; // of the bodies of a set
    std::map<string, InkGroundPtr> grounds;
    std::set<string> told; // notes that were already given

    std::shared_ptr<Slot> slot(const string& id) {
        std::lock_guard<std::mutex> lock(mu);
        auto& s = slots[id];
        if (!s)
            s = std::make_shared<Slot>();
        return s;
    }
};

class Record {
    fs::path root;
    RecordOptions o;
    Blob shot;
    std::unique_ptr<Blob> added; // paint of single frames that came later than the shot
    const Json* track;
    string group;
    int frameCount = 0;
    std::map<string, std::shared_ptr<Actor>> actors;
    std::map<string, std::shared_ptr<Shapes>> shapes;
    std::map<string, Solid> solids;
    std::map<string, PicturePtr> pictures; // cards and faces
    std::map<string, InkShapePtr> bodies;  // of the set, unless the whole film keeps them
    std::map<string, InkGroundPtr> grounds;
    std::map<string, int> firstMaterial;  // of a thing that keeps its name through the shot
    std::map<int, const Json*> firstSeen; // that thing where it first appears, by its first material
    int materialCount = 0;
    std::set<string> missing;
    Json cards;
    std::shared_ptr<Gallery> gallery; // of the film this is a piece of

    // Something the reader has no answer to. Leaving it out has to be a decision of whoever asks.
    void unknown(const string& what) { missing.insert(what); }

    int entry(const char* table, int k) const {
        const auto& l = list(track->at(table), table);
        return l.at(size_t(k)).integer(table, 0, 1 << 24);
    }
    const Json& item(const char* table, int i) const {
        const auto& l = list(shot.info.at(table), table);
        if (i < 0 || size_t(i) >= l.size())
            throw runtime_error(string(table) + " has no entry " + std::to_string(i));
        return l[size_t(i)];
    }
    const Actor& actor(const string& name) {
        auto& a = actors[name];
        if (!a && gallery) {
            std::lock_guard<std::mutex> lock(gallery->mu);
            const auto known = gallery->actors.find(name);
            if (known != gallery->actors.end())
                a = known->second;
        }
        if (!a)
            a = std::make_shared<Actor>(root / "aktorzy" / fs::u8path(name + ".json"));
        return *a;
    }
    const Shapes& shape(const string& name) {
        auto& s = shapes[name];
        if (!s)
            s = std::make_shared<Shapes>(root / "aktorzy" / fs::u8path(name + "-" + group + ".baza.json"));
        return *s;
    }
    static string safe(const string& name) {
        if (name.empty() || name.find_first_of("/\\:") != string::npos || name[0] == '.')
            throw runtime_error("Unexpected file name in a record");
        return name;
    }
    Picture decode(const std::vector<u8>& bytes, const string& name) const {
        if (!o.decode)
            throw runtime_error("No decoder for the pictures of a record");
        Picture p;
        try {
            p = o.decode(bytes);
        } catch (const std::exception& e) {
            throw runtime_error("Cannot decode " + name + ". " + e.what());
        }
        if (p.width < 1 || p.height < 1 || p.rgba.size() != size_t(p.width) * size_t(p.height) * 4)
            throw runtime_error("Cannot decode " + name);
        return p;
    }
    Picture inside(const string& name, const Blob& from) const {
        // A record that never leaves the memory of a computer keeps its pictures open: rows of RGBA.
        if (list(list(from.info.at("spis").at(name), "spis", 3)[2], "spis").size() == 3) {
            const auto v = from.get<u8>(name, {-1, -1, 4});
            if (!v.count || v.shape[0] > 32768 || v.shape[1] > 32768)
                throw runtime_error("Unexpected size of " + name);
            Picture p;
            p.width = int(v.shape[1]);
            p.height = int(v.shape[0]);
            p.rgba.assign(v.data, v.data + v.count);
            return p;
        }
        const auto v = from.get<u8>(name, {-1});
        return decode({v.data, v.data + v.count}, name);
    }
    Picture inside(const string& name) const { return inside(name, shot); }
    // Paint that the recording engine works out from rules of its own can come in a file next to the shot, so
    // the shot does not have to be recorded again. It belongs to one recording and says to which.
    void supplement(const fs::path& path) {
        const fs::path file = fs::path(path).replace_extension(".widoki");
        if (!fs::exists(file))
            return;
        added = std::make_unique<Blob>(Blob::packed(file));
        if (added->info.at("format").text("format") != "widoki-postaci/1")
            throw runtime_error("Unknown format of " + file.filename().u8string());
        auto digest = [](const fs::path& p) {
            std::ifstream in(p, std::ios::binary);
            return sourceId(in, fs::file_size(p));
        };
        const Json& source = added->info.at("zrodlo");
        if (source.at("json").text("zrodlo") != digest(path) ||
            source.at("bin").text("zrodlo") != digest(fs::path(path).replace_extension(".bin")))
            throw runtime_error(file.filename().u8string() + " was made for another recording of this shot");
    }
    // The number a frame of this track has in the film.
    int filmFrame(int k) const { return track->has("klatki") ? entry("klatki", k) : k; }
    // What that file adds to one thing in one frame, or nothing.
    const Json* more(int k, const string& id) const {
        if (!added || !added->info.at("tory").has(o.track))
            return nullptr;
        const Json& frames = added->info.at("tory").at(o.track);
        const string name = std::to_string(filmFrame(k));
        return frames.has(name) && frames.at(name).has(id) ? &frames.at(name).at(id) : nullptr;
    }

  public:
    Record(const fs::path& path, const RecordOptions& options)
        : root(fs::absolute(path).parent_path().parent_path()), o(options), shot(path) {
        read(path);
    }
    Record(Blob&& piece, const fs::path& home, const RecordOptions& options, std::shared_ptr<Gallery> film)
        : root(home), o(options), shot(std::move(piece)), gallery(std::move(film)) {
        o.start = 0;
        o.frames = int(list(shot.info.at("tory").at(o.track).at("chwila"), "chwila", 1).size());
        read({});
    }

  private:
    void read(const fs::path& path) {
        const Json& j = shot.info;
        if (j.at("wersja").integer("wersja", 0, 1000) != 2)
            throw runtime_error("Expected a record of version 2");
        if (!j.at("tory").has(o.track))
            throw runtime_error("This shot has no track " + o.track);
        track = &j.at("tory").at(o.track);
        group = safe(j.get("grupa", "-"));
        frameCount = int(list(track->at("chwila"), "chwila").size());
        if (!frameCount)
            throw runtime_error("Track " + o.track + " of this shot has a camera and no cast");
        if (o.start < 0 || o.frames < 1 || o.start > frameCount - o.frames)
            throw runtime_error("This shot has frames 0 to " + std::to_string(frameCount - 1));
        if (!(o.aspect > .05f && o.aspect < 20))
            throw runtime_error("Unexpected shape of the frame");
        if (!path.empty())
            supplement(path);
        const auto& left = list(j.at("nieznane"), "nieznane");
        for (const auto& n : left)
            unknown("not recorded: " + n.dump().substr(0, 80));
        for (const auto& m : list(j.at("chwile"), "chwile"))
            for (const auto& ob : list(m.at("ob"), "ob")) {
                const string id = ob.at("id").text("id");
                if (!firstMaterial.emplace(id, materialCount).second)
                    continue;
                firstSeen[materialCount] = &ob;
                materialCount += block;
            }
        if (materialCount > 8192)
            throw runtime_error("This shot has more things than Forge has materials");
        // What is decided once is decided from the whole shot. A frame has to look the same whether it is
        // asked for alone, in a piece of the shot or in all of it.
        for (int k = 0; k < frameCount; ++k)
            want(k);
        for (int k = 0; k < frameCount; ++k)
            for (const auto& m : mirrors(k)) {
                const Through other(*this, m.track);
                want(m.frame);
            }
        if (!o.drawn)
            settle();
        for (int k = o.start; k < o.start + o.frames; ++k) {
            survey(k);
            for (const auto& m : mirrors(k)) {
                const Through other(*this, m.track);
                survey(m.frame);
                if (!soft(m.frame).empty())
                    unknown("a figure out of focus in a mirror");
                if (!mirrors(m.frame).empty())
                    unknown("a mirror in a mirror");
            }
        }
        if (o.unknown) {
            o.unknown->insert(missing.begin(), missing.end());
            return;
        }
        if (!missing.empty()) {
            string all;
            std::unique_lock<std::mutex> lock;
            if (gallery)
                lock = std::unique_lock<std::mutex>(gallery->mu);
            for (const auto& m : missing)
                if (!gallery || !o.partial || gallery->told.insert(m).second)
                    all += "\n  " + m;
            if (!o.partial)
                throw runtime_error("This shot uses what Forge cannot draw yet:" + all +
                                    "\nAdd --partial to see it without them.");
            if (o.notes && !all.empty())
                *o.notes << "Left out of the picture:" << all << '\n';
        }
    }

  public:
    // What a mirror shows is a track of its own in the same shot: a camera behind the glass, the set and the
    // figures as they are seen from there.
    struct Mirror {
        string track;
        int frame;
        std::shared_ptr<const InkReflection> glass;
    };
    std::vector<Mirror> mirrors(int k) const {
        std::vector<Mirror> out;
        for (int n : works(k)) {
            const Json& j = item("prace", n);
            if (!o.drawn || j.at("op").text("op") != "lustro")
                continue;
            const Json& p = j.at("param");
            auto g = std::make_shared<InkReflection>();
            g->at = vec(p.at("P"), "P");
            g->out = unit(vec(p.at("n"), "n"));
            g->along = unit(vec(p.at("U"), "U"));
            g->box = four(p.at("B"), "B");
            g->tint = vec(p.at("barwa"), "barwa");
            g->share = real(p, "ile");
            g->slack = real(p, "luz");
            g->dims = p.has("szyba") ? std::clamp(real(p, "szyba"), 0.f, 1.f) : -1.f;
            const auto cover = shot.get<u8>(p.at("maska").text("maska"), {-1, -1});
            if (cover.shape[0] < 2 || cover.shape[1] < 2 || cover.shape[0] > 4096 || cover.shape[1] > 4096 ||
                !(g->box[1] > g->box[0] && g->box[3] > g->box[2]))
                throw runtime_error("A mirror has no size");
            Picture c;
            c.width = int(cover.shape[1]);
            c.height = int(cover.shape[0]);
            c.rgba.resize(4 * cover.count, 255);
            for (size_t i = 0; i < cover.count; ++i)
                c.rgba[4 * i] = cover.data[i];
            c.passing = true;
            g->cover = std::make_shared<Picture>(std::move(c));
            const string name = p.at("tor").text("tor");
            if (!shot.info.at("tory").has(name))
                throw runtime_error("This shot has no track " + name);
            const int frames = int(list(shot.info.at("tory").at(name).at("chwila"), "chwila", 1).size());
            out.push_back({name, p.at("klatka").integer("klatka", 0, frames - 1), g});
        }
        return out;
    }
    // While it lives, frames are those of another track.
    class Through {
        Record& r;
        const Json* track;
        string name;

      public:
        Through(Record& record, const string& other) : r(record), track(record.track), name(record.o.track) {
            r.track = &r.shot.info.at("tory").at(other);
            r.o.track = other;
        }
        Through(const Through&) = delete;
        Through& operator=(const Through&) = delete;
        ~Through() {
            r.track = track;
            r.o.track = name;
        }
    };
    int materials() const { return std::max(1, materialCount); }
    int frame(double seconds) const { return std::clamp(int(std::lround(seconds * 24)), 0, frameCount - 1); }

    Camera camera(int k) const {
        const auto c = shot.get<float>(track->at("kamera").text("kamera"), {-1, 15});
        if (size_t(k) >= c.shape[0])
            throw runtime_error("The camera of this shot is too short");
        const float* v = c.data + 15 * k;
        Camera r{{v[0], v[1], v[2]},
                 unit({v[3], v[4], v[5]}),
                 unit({v[6], v[7], v[8]}),
                 unit({v[9], v[10], v[11]})};
        if (!(v[12] > .01f && v[12] < 170))
            throw runtime_error("Unexpected angle of the camera");
        if (!(std::abs(v[13]) < 4 && std::abs(v[14]) < 4))
            throw runtime_error("Unexpected shift of the frame");
        r.tangent = std::tan(v[12] * pi / 360);
        r.shift = {v[13], v[14]};
        r.half = 540 * std::max(1.f, 1 / o.aspect);
        return r;
    }

  private:
    struct Sheet { // a face wrapped around a cylinder in the space of the head
        float low, top, angle, radius, axis, bend, chin;
        int width, height;
        // The axis moves back along the neck, which lies behind the face.
        float axisAt(float z) const { return axis + bend * smooth(0, 1, (chin + .010f - z) / .070f); }
    };
    static Sheet sheet(const Json& j) {
        Sheet s{real(j, "z0"),
                real(j, "z1"),
                real(j, "kat"),
                real(j, "prom"),
                real(j, "os"),
                real(j, "sz"),
                real(j, "dol"),
                j.at("w").integer("w", 4, 16384),
                j.at("h").integer("h", 4, 16384)};
        if (!(s.angle > .1f && s.angle < pi && s.radius > 1e-4f))
            throw runtime_error("Unexpected layout of a face");
        return s;
    }
    static u32 wrap(const Sheet& s, V h) {
        const float axis = s.axisAt(h.z), angle = std::atan2(h.x, axis - h.y),
                    dense = float(s.width) / (2 * s.angle * s.radius);
        if (!(std::abs(angle) < s.angle - .02f))
            return 0;
        const float u = .5f + angle * s.radius * dense / float(s.width),
                    v = (s.top - h.z) * dense / float(s.height);
        return v > 0 && v < 1 ? inkOver(u, v) : 0;
    }
    // How far the skin lies from the axis of that cylinder, as a share of its radius, for every eighth texel.
    struct Relief {
        int width = 0, height = 0;
        std::vector<float> share;
    };
    std::map<string, Relief> reliefs;
    const Relief& relief(const Actor& a, const string& name, const Sheet& s) {
        Relief& r = reliefs[name + "/" + std::to_string(s.width) + "/" + std::to_string(s.height)];
        if (r.width)
            return r;
        r.width = (s.width + 7) / 8;
        r.height = (s.height + 7) / 8;
        r.share.assign(size_t(r.width) * size_t(r.height), 0);
        const float dense = float(s.width) / (2 * s.angle * s.radius);
        for (size_t i = 0; i < a.triangles.count / 3; ++i) {
            if (!a.face[i])
                continue;
            float x[3], y[3], far[3];
            for (size_t k = 0; k < 3; ++k) {
                const float* p = &a.rest.data[3 * size_t(a.triangles[3 * i + k])];
                const float axis = s.axisAt(p[2]);
                x[k] = (float(s.width) / 2 + std::atan2(p[0], axis - p[1]) * s.radius * dense) / 8;
                y[k] = (s.top - p[2]) * dense / 8;
                far[k] = std::hypot(p[0], axis - p[1]) / s.radius;
            }
            const float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
            const auto [left, right] = std::minmax({x[0], x[1], x[2]});
            const auto [top, bottom] = std::minmax({y[0], y[1], y[2]});
            if (std::abs(area) < 1e-9f || right - left > float(r.width) / 2) // behind the head
                continue;
            for (int v = std::max(0, int(top - 1)); v < std::min(r.height, int(bottom + 2)); ++v)
                for (int u = std::max(0, int(left - 1)); u < std::min(r.width, int(right + 2)); ++u) {
                    const float px = float(u) + .5f - x[0], py = float(v) + .5f - y[0],
                                b = (px * (y[2] - y[0]) - (x[2] - x[0]) * py) / area,
                                c = ((x[1] - x[0]) * py - px * (y[1] - y[0])) / area;
                    if (b < -.2f || c < -.2f || b + c > 1.2f)
                        continue;
                    float& share = r.share[size_t(v) * size_t(r.width) + size_t(u)];
                    share = std::max(share, far[0] * (1 - b - c) + far[1] * b + far[2] * c);
                }
        }
        return r;
    }
    // A pen draws one width on the picture of the film. Unrolled on a cylinder, a stroke on the nose is as
    // wide as one on the cheek, but the nose stands further from the axis and stretches it again. This takes
    // the stretch out of every crossing of a row with a stroke. Long crossings run along the row and stay.
    static void even(Picture& p, const Relief& r) {
        std::vector<float> line(size_t(p.width));
        for (int y = 0; y < p.height; ++y) {
            u8* row = &p.rgba[4 * size_t(y) * size_t(p.width)];
            std::fill(line.begin(), line.end(), 0.f);
            bool any = false;
            for (int x = 0; x < p.width;) {
                if (!row[4 * x + 2]) {
                    ++x;
                    continue;
                }
                int end = x;
                float sum = 0, middle = 0;
                for (; end < p.width && row[4 * end + 2]; ++end) {
                    sum += float(row[4 * end + 2]);
                    middle += float(row[4 * end + 2]) * (float(end) + .5f);
                }
                middle /= sum;
                const size_t at = size_t(std::min(y / 8, r.height - 1)) * size_t(r.width) +
                                  size_t(std::clamp(int(middle / 8), 0, r.width - 1));
                float share = r.share[at] > 0 ? std::clamp(r.share[at], .7f, 2.5f) : 1.f;
                share += (1 - share) * smooth(24, 60, float(end - x));
                const float half = float(end - x) / (2 * share) + 1;
                const int last = std::min(p.width, int(middle + half) + 2);
                for (int u = std::max(0, int(middle - half) - 1); u < last; ++u) {
                    // The mean of the old stroke over the texels that this one stands for.
                    const float a = middle + (float(u) - middle) * share, b = a + share;
                    float covered = 0;
                    for (int q = std::max(x, int(std::floor(a))); q < std::min(end, int(std::ceil(b))); ++q)
                        covered += float(row[4 * q + 2]) *
                                   std::max(0.f, std::min(b, float(q + 1)) - std::max(a, float(q)));
                    line[size_t(u)] = std::max(line[size_t(u)], covered / share);
                }
                any = true;
                x = end;
            }
            if (any)
                for (int x = 0; x < p.width; ++x)
                    row[4 * x + 2] = u8(std::clamp(line[size_t(x)] + .5f, 0.f, 255.f));
        }
    }
    // A face is one picture, or the first of a row of pictures that each change a part of it.
    PicturePtr face(const Json& j, const Relief& r) {
        std::vector<string> names;
        if (j.has("warstwy"))
            for (const auto& n : list(j.at("warstwy"), "warstwy", 1))
                names.push_back(n.text("warstwy"));
        else
            names.push_back(j.at("mapa").text("mapa"));
        string key;
        for (const auto& n : names)
            key += n + "|";
        auto& p = pictures[key];
        if (p)
            return p;
        Picture all = inside(names[0]);
        for (size_t i = 1; i < names.size(); ++i) {
            const Picture next = inside(names[i]);
            if (next.width != all.width || next.height != all.height)
                throw runtime_error("The layers of a face differ in size");
            for (size_t k = 0; k < all.rgba.size(); k += 4) {
                const u8* c = &next.rgba[k];
                if (c[0] == 127 && !c[1] && !c[2])
                    all.rgba[k] = all.rgba[k + 1] = all.rgba[k + 2] = 0;
                else if (c[0] || c[1] || c[2])
                    std::copy(c, c + 3, &all.rgba[k]);
            }
        }
        even(all, r);
        return p = std::make_shared<Picture>(std::move(all));
    }
    // Bones and shapes to places and normals, one for every welded vertex.
    void pose(const Json& ob, const Actor& a, std::vector<V>& at, std::vector<V>& normals) {
        const string name = ob.at("aktor").text("aktor");
        if (ob.has("dokladne") && ob.at("dokladne").type == Json::List) { // the mesh as it stood in the film
            const auto& exact = list(ob.at("dokladne"), "dokladne", 2);
            const int all = int(a.rest.shape[0]);
            const auto p = shot.get<float>(exact[0].text("dokladne"), {all, 4}),
                       d = shot.get<float>(exact[1].text("dokladne"), {all, 4});
            at.resize(a.first.count);
            normals.resize(a.first.count);
            for (size_t i = 0; i < a.first.count; ++i) {
                const size_t k = 4 * size_t(a.first[i]);
                at[i] = {p[k], p[k + 1], p[k + 2]};
                const V r{d[k], d[k + 1], d[k + 2]};
                const float l = length(r);
                normals[i] = l > 1e-9f ? r / l : V{0, 0, 1};
            }
            return;
        }
        const Shapes& s = shape(name);
        const size_t n = a.first.count;
        if (s.mean.shape[0] != n)
            throw runtime_error("The shapes of " + name + " belong to another mesh");
        const int row = ob.at("odk").integer("odk", 0, 1 << 24);
        const auto bones = shot.get<float>(ob.at("kosci").text("kosci"), {a.boneCount, 3, 4});
        auto bend = [&](const View<float>& mean, const View<std::int8_t>& basis, const string& table,
                        bool onRest) {
            const auto factors = shot.get<float>(table, {-1, -1});
            const size_t count = basis.shape[0], zones = count ? factors.shape[1] / count : 0;
            if (size_t(row) >= factors.shape[0] || zones * count != factors.shape[1])
                throw runtime_error(table + " has an unexpected shape");
            const float* f = factors.data + size_t(row) * factors.shape[1];
            std::vector<V> out(n);
            std::vector<u32> zone(n);
            for (size_t i = 0; i < n; ++i) {
                const float* m = mean.data + 4 * i;
                out[i] = {m[0], m[1], m[2]};
                if (onRest) {
                    const float* r = a.rest.data + 3 * a.first[i];
                    out[i] = out[i] + V{r[0], r[1], r[2]};
                }
                zone[i] = u32(s.mean[4 * i + 3]);
                if (zone[i] >= zones && count)
                    throw runtime_error("A vertex of " + name + " has no zone of shapes");
            }
            for (size_t k = 0; k < count; ++k) {
                const std::int8_t* b = basis.data + 4 * n * k;
                for (size_t i = 0; i < n; ++i) {
                    const float c = f[zone[i] * count + k];
                    out[i].x += c * b[4 * i];
                    out[i].y += c * b[4 * i + 1];
                    out[i].z += c * b[4 * i + 2];
                }
            }
            return out;
        };
        at = bend(s.mean, s.basis, name + ".wsp_ksztalt", true);
        normals = bend(s.normalMean, s.normalBasis, name + ".wsp_normalne", false);
        for (size_t i = 0; i < n; ++i) {
            float m[12]{};
            for (int j = 0; j < 4; ++j) {
                const float w = a.boneWeights[4 * a.first[i] + size_t(j)] / 255.f;
                if (w > 0)
                    for (int k = 0; k < 12; ++k)
                        m[k] += w * bones[size_t(12 * a.boneIds[4 * a.first[i] + size_t(j)] + k)];
            }
            const V p = at[i], d = normals[i];
            at[i] = {m[0] * p.x + m[1] * p.y + m[2] * p.z + m[3], m[4] * p.x + m[5] * p.y + m[6] * p.z + m[7],
                     m[8] * p.x + m[9] * p.y + m[10] * p.z + m[11]};
            const V r{m[0] * d.x + m[1] * d.y + m[2] * d.z, m[4] * d.x + m[5] * d.y + m[6] * d.z,
                      m[8] * d.x + m[9] * d.y + m[10] * d.z};
            const float l = length(r);
            normals[i] = l > 1e-9f ? r / l : V{0, 0, 1};
        }
    }

  public:
    // What a traced picture needs to know about a figure or a prop besides its mesh.
    struct Thing {
        const Json* ob = nullptr;
        int base = 0, lamp = 0;
        const Actor* actor = nullptr;
        PicturePtr face;
        std::array<std::array<V, 3>, 64> tones{};
        std::vector<bool> shines = std::vector<bool>(64, false);
    };
    struct Moment {
        Build build;
        std::vector<Thing> things;
        std::shared_ptr<InkPose> ink = std::make_shared<InkPose>();
        V focus{};                  // the head of the first figure
        V light{}, shade{}, deep{}; // factors of the colours under its light
    };

  private:
    static bool same(const Json& a, const Json& b) {
        return a.at("punkt").type == Json::Null && b.at("punkt").type == Json::Null &&
               length(vec(a.at("kier"), "kier") - vec(b.at("kier"), "kier")) < .02f;
    }
    static InkLamp lamp(const Json& j, V subject) {
        InkLamp l;
        // A bulb hangs where its own light is, and then the direction is the one that was recorded.
        V way = j.at("punkt").type == Json::Null ? V{} : vec(j.at("punkt"), "punkt") - subject;
        l.key = unit(length(way) > 1e-4f ? way : vec(j.at("kier"), "kier"));
        if (j.at("punkt").type != Json::Null) {
            l.bulb = vec(j.at("punkt"), "punkt");
            l.hangs = true;
        }
        l.rim = unit(vec(j.at("rim_kier"), "rim_kier"));
        if (j.at("rim").type != Json::Null) {
            l.rimColor = color(j.at("rim"), "rim");
            l.rimWidth = real(j, "rim_szer");
        }
        return l;
    }
    static int mapIndex(InkPose& ink, const PicturePtr& p) {
        const auto it = std::find(ink.maps.begin(), ink.maps.end(), p);
        if (it != ink.maps.end())
            return int(it - ink.maps.begin());
        ink.maps.push_back(p);
        return int(ink.maps.size()) - 1;
    }
    // Paint that is neither on the mesh nor on the face. Only what the camera of the film saw counts here.
    void views(InkPose& ink, const Thing& t, const Json* extra) {
        const Json& ob = *t.ob;
        const int first = int(ink.views.size());
        if (extra)
            views(ink, ob, extra->at("widoki"), *added);
        if (ob.has("widoki") && ob.at("widoki").type != Json::Null)
            views(ink, ob, ob.at("widoki"), shot);
        for (int f = 0; f < block; ++f) {
            ink.styles[size_t(t.base + f)].view = first;
            ink.styles[size_t(t.base + f)].views = int(ink.views.size()) - first;
        }
    }
    void views(InkPose& ink, const Json& ob, const Json& sets, const Blob& from) {
        for (const auto& set : list(sets, "widoki")) {
            const string& frame = set.at("uklad").text("uklad");
            const Place where =
                            frame == "swiat" ? Place{} : place(ob.at(frame == "M" ? "M" : "glowa"), "widoki"),
                        back = where.inverse();
            for (const auto& j : list(set.at("L"), "widoki")) {
                if (j.at("nazwa").text("nazwa") != "film")
                    continue;
                const auto& p = list(j.at("P"), "widoki", 12);
                V rows[3];
                float add[3];
                for (size_t i = 0; i < 3; ++i) {
                    const V r{float(number(p[4 * i], "P")), float(number(p[4 * i + 1], "P")),
                              float(number(p[4 * i + 2], "P"))};
                    rows[i] = back.x * r.x + back.y * r.y + back.z * r.z;
                    add[i] = dot(r, back.at) + float(number(p[4 * i + 3], "P"));
                }
                InkView v;
                v.right = rows[0];
                v.down = rows[1];
                v.ahead = rows[2];
                v.at = {add[0], add[1], add[2]};
                v.from = real(j, "zs") - real(j, "r2");
                v.range = 2 * real(j, "r2");
                const string& name = j.at("mapa").text("mapa");
                auto& picture = pictures["view:" + name];
                if (!picture)
                    picture = std::make_shared<Picture>(inside(name, from));
                v.map = mapIndex(ink, picture);
                ink.views.push_back(v);
            }
        }
    }
    // Paint and strokes of the 64 fields of one thing, seen at so many pixels to a metre.
    void dress(Moment& m, Thing& t, const Json& light, const Json& scene, float scale) {
        const Json& ob = *t.ob;
        InkPose& ink = *m.ink;
        const V stroke = color(light.at("kreska"), "kreska");
        const float share = real(light, "kreska_ile"), smallest = real(scene, "wyspa");
        for (int f = 0; f < fieldsPerFigure; ++f) {
            InkStyle& s = ink.styles[size_t(t.base + f)];
            const auto& tones = t.tones[size_t(f)];
            s.light = tones[0];
            s.shade = tones[1];
            s.deep = tones[2];
            s.line = blend(tones[2], stroke, share);
            s.edge = real(light, "prog") + real(ob, "prog", 0);
            s.deepEdge = real(light, "prog2", -9);
            s.flat = t.shines[size_t(f)];
            s.weight = s.flat ? 0 : real(scene, "kontur");
            s.lamp = t.lamp;
            s.pairs = int(ink.pairs.size()) - 1;
            s.row = f;
            s.first = t.base;
            s.lead = t.base;
            s.soft = real(scene, "sig_ton") / 7;
            s.gap = real(scene, "prog_glebi") / .02f;
            s.patch = smallest;
            s.body = t.base / block % 512;
        }
        if (!t.actor)
            return;
        const Actor& a = *t.actor;
        const Json& info = a.file.info;
        const auto &rims = list(info.at("rim"), "rim", 64), &steps = list(info.at("skoki"), "skoki", 64),
                   &groups = list(info.at("grupy"), "grupy");
        for (int f = 0; f < fieldsPerFigure; ++f) {
            InkStyle& s = ink.styles[size_t(t.base + f)];
            const int g = a.group[size_t(f)];
            const string kind = size_t(g) < groups.size() ? groups[size_t(g)].text("grupy") : "";
            s.lead = t.base + int(std::find(a.group.begin(), a.group.end(), g) - a.group.begin());
            s.rim = float(number(rims[size_t(f)], "rim"));
            if (kind == "twarz") {
                s.soft *= .45f;
                s.patch = smallest * real(info, "wyspa_twarzy", 1);
            } else if (kind == "oko") { // eyes and teeth: small, and drawn in two tones on purpose
                s.soft *= .13f;
                s.patch = 0;
                s.deepEdge = -9;
            } else if (kind == "cialo" && real(info, "uprosc", 0) > 0)
                s.patch = std::max(smallest, .015f);
            const auto& step = list(steps[size_t(f)], "skoki", 3);
            const float deeper = float(number(step[0], "skoki"));
            if (deeper > 1) {
                s.relief = deeper;
                s.gapLow = float(number(step[1], "skoki"));
                s.gapHigh = float(number(step[2], "skoki"));
            }
        }
        // Shade on a small face is thinner and lighter: eyes and a mouth have to stay shapes of their own.
        if (o.drawn && info.has("krawedz") && info.at("krawedz").type == Json::Object && scale < 620) {
            const float less = .34f * std::min(1.f, (620 - scale) / 350);
            for (const auto& j : list(info.at("krawedz").at("skora"), "skora")) {
                const int f = j.integer("skora", 0, fieldsPerFigure - 1);
                const string& name = a.names[size_t(f)];
                if (name == "szyja" || name == "jama" || name == "zeby" || name == "jezyk" || name == "linia")
                    continue;
                InkStyle& s = ink.styles[size_t(t.base + f)];
                s.shade = blend(s.shade, s.light, less);
                s.deep = blend(s.deep, s.light, less);
                s.line = blend(s.deep, stroke, share);
                s.edge -= .10f * std::min(1.f, (620 - scale) / 40);
            }
        }
        for (int l = 0; l < int(a.layers.size()); ++l) {
            InkStyle& s = ink.styles[size_t(t.base + fieldsPerFigure + l)];
            s = ink.styles[size_t(t.base)];
            s.map = mapIndex(ink, a.layers[size_t(l)]);
        }
        if (t.face)
            for (int f = 0; f < block; ++f)
                ink.styles[size_t(t.base + f)].over = mapIndex(ink, t.face);
        for (const auto& [name, tone] : {std::pair{"szyja", -.6f}, {"x21", .6f}})
            if (const int f = a.field(name); f >= 0)
                ink.styles[size_t(t.base + f)].tone = tone; // the shadow of the jaw, the light on a brow
        if (ob.has("brwi") && ob.at("brwi").type == Json::Text)
            for (auto name : {"brwi", "x21"})
                if (const int f = a.field(name); f >= 0)
                    ink.styles[size_t(t.base + f)].gap = 1e9f; // no step from a brow draws a stroke
    }

    void figure(Moment& m, Thing& t, int index, const Camera& eye, V key) {
        const Json& ob = *t.ob;
        const Actor& a = *t.actor;
        const Json& info = a.file.info;
        std::vector<V> at, normals;
        pose(ob, a, at, normals);
        const size_t faces = a.triangles.shape[0];
        const int version = ob.at("pola").integer("pola", 0, 99);
        const auto fields =
            a.file.get<std::int16_t>(version ? "pole." + std::to_string(version) : "pole", {int(faces)});
        // Which triangles hide may differ between the tracks, and the list may name none.
        const Json* ends = ob.has("konce") && ob.at("konce").type == Json::Object ? &ob.at("konce") : nullptr;
        const string track = ends && ends->has(o.track) ? o.track : "h";
        const string& mask =
            ends && ends->has(track) ? ends->at(track).text("konce") : ob.at("ukryte").text("ukryte");
        const auto hidden = shot.get<u8>(mask, {int((faces + 7) / 8)});
        const Place head = place(ob.at("glowa"), "glowa"), back = head.inverse();
        const bool casts = truth(ob, "rzuca", true);
        const bool wrapped = t.face != nullptr;
        const Sheet around = wrapped ? sheet(ob.at("twarz_uklad")) : Sheet{};

        // The light of a face falls on a smooth egg and not on every bump of the mesh.
        V middle{}, radii{1, 1, 1};
        float egg = 0, chin = -1e9f;
        if (info.has("zastepcza") && info.at("zastepcza").type == Json::Object) {
            const Json& z = info.at("zastepcza");
            middle = vec(z.at("srodek"), "srodek");
            radii = vec(z.at("promien"), "promien");
            egg = real(z, "ile");
            chin = real(z, "dol") - .012f;
        }
        auto round = [&](V rest, V n) {
            const V e = rest - middle;
            float share = (o.drawn ? egg : 1) * smooth(0, .05f, rest.z - chin);
            if (share <= 0)
                return n;
            const V even = head.normal(unit(
                V{e.x / square_(radii.x), e.y / square_(radii.y), e.z / square_(radii.z)} + V{0, -1e-9f, 0}));
            // Traced light keeps the shape of a nose. Only what is turned inwards, like the inner side of
            // lips that are pressed together, takes the light of the egg, and only at the front: by the ears
            // such a side belongs in the shade.
            if (!o.drawn)
                share *= (1 - smooth(.1f, .5f, dot(n, even))) * smooth(0, .3f, -e.y / radii.y);
            const V r = blend(n, even, share);
            const float l = length(r);
            return l > 1e-6f ? r / l : n;
        };
        // The height of the jaw above a point of the neck, from the chin at the front to the ears.
        std::vector<float> jaw;
        float deep = 0, wider = 0;
        // Some faces and the skin below them are lit as if the lamp stood on the side of the viewer: a lamp
        // behind the head would drown them in one shade. The shape under that light is an egg again.
        bool frontal = false;
        float frontalFrom = 0;
        V ball{}, across{1, 1, 1};
        const V toward = back.turn(key), viewer{toward.x, -std::abs(toward.y) - .75f, toward.z};
        int skin = a.field("skora"), neck = a.field("szyja");
        if (info.has("malarz") && info.at("malarz").has("szyja") &&
            info.at("malarz").at("szyja").type == Json::Object && neck >= 0) {
            const Json& j = info.at("malarz").at("szyja");
            for (const auto& z : list(j.at("zuchwa"), "zuchwa", 2))
                jaw.push_back(float(number(z, "zuchwa")));
            deep = 9;
            if (j.has("ile")) {
                deep = float(number(list(j.at("ile"), "ile", 2)[0], "ile"));
                wider = float(number(j.at("ile").list[1], "ile"));
            }
            if (o.drawn && truth(j, "od_przodu", false)) {
                const auto& k = list(j.at("kula"), "kula", 6);
                float v[6];
                for (size_t i = 0; i < 6; ++i)
                    v[i] = float(number(k[i], "kula"));
                frontal = v[3] > 0 && v[4] > 0 && v[5] > 0;
                ball = {v[0], v[1], v[2]};
                across = {v[3], v[4], v[5]};
                frontalFrom = real(j, "dol") - .16f;
            }
        }
        const int cloth = [&] { // the group of everything that is not face, eye, hair or brow
            const auto& g = list(info.at("grupy"), "grupy");
            for (size_t i = 0; i < g.size(); ++i)
                if (g[i].text("grupy") == "cialo")
                    return int(i);
            return -1;
        }();
        const bool above = toward.z > -.25f;
        const V lamp = unit(key);
        // Half a step across the light, towards where the head looks. It keeps the normals below from turning
        // round between two corners of a triangle where the real ones point at the lamp.
        const V ahead = back.y * -1.f, slant = ahead - lamp * dot(ahead, lamp),
                aside = unit(length(slant) > 1e-3f
                                 ? slant
                                 : cross(lamp, std::abs(lamp.z) < .9f ? V{0, 0, 1} : V{1, 0, 0})) *
                        .5f;
        // The normal that gives such a place its tone, as close to the real one as that allows.
        auto facing = [&](V rest, V n) {
            const V d = rest - ball,
                    e{d.x / square_(across.x), d.y / square_(across.y), d.z / square_(across.z)};
            const float tone =
                std::clamp(dot(e, viewer) / std::max(1e-9f, length(e) * length(viewer)) + .12f, -1.f, 1.f);
            return lamp * tone + unit(n - lamp * dot(n, lamp) + aside) * std::sqrt(1 - tone * tone);
        };
        auto below = [&](V r) { // metres below the jaw
            if (jaw.empty())
                return -1.f;
            const float x = std::clamp((-r.y + .09f) / .23f, 0.f, 1.f) * float(jaw.size() - 1);
            const size_t i = std::min(size_t(x), jaw.size() - 2);
            return jaw[i] + (jaw[i + 1] - jaw[i]) * (x - float(i)) - r.z - .0005f;
        };

        // The rim of light on a face that is close follows the head and not the whole figure.
        if (o.drawn && info.has("krawedz") && info.at("krawedz").type == Json::Object) {
            const Json& e = info.at("krawedz");
            const float scale = real(ob, "skala", 1);
            const bool close = eye.perMetre(vec(ob.at("srodek"), "srodek")) * scale >= 300;
            for (const auto& f : list(e.at("skora"), "skora"))
                m.ink->styles[size_t(t.base + f.integer("skora", 0, fieldsPerFigure - 1))].skin = true;
            if (close)
                for (const auto& f : list(e.at("twarz"), "twarz")) {
                    InkStyle& s = m.ink->styles[size_t(t.base + f.integer("twarz", 0, fieldsPerFigure - 1))];
                    s.front = real(e, "przod");
                    s.head = real(e, "luz") * scale;
                }
        }

        Build& b = m.build;
        std::vector<u32> plain(a.weld.count, ~0u), masked(wrapped ? a.weld.count : 0, ~0u);
        auto corner = [&](u32 i, bool onFace) {
            Corner c;
            const u32 w = a.weld[i];
            c.m.rest = {a.rest[3 * i], a.rest[3 * i + 1], a.rest[3 * i + 2]};
            c.v = {at[w], normals[w], a.uv[2 * i], a.uv[2 * i + 1]};
            if (onFace) {
                c.v.n = round(c.m.rest, c.v.n);
                c.m.over = wrapped ? wrap(around, back(c.v.p)) : 0;
            }
            return c;
        };
        auto painted = [&](int layer, const Corner* c) { // field of the table in the middle of a triangle
            return paintAt(*a.layers[size_t(layer)], (c[0].v.u + c[1].v.u + c[2].v.u) / 3,
                           (c[0].v.v + c[1].v.v + c[2].v.v) / 3);
        };
        for (size_t i = 0; i < faces; ++i) {
            if (hidden[i >> 3] >> (7 - (i & 7)) & 1)
                continue;
            const u32* v = &a.triangles.data[3 * i];
            const bool onFace = a.face[i] && egg > 0;
            b.extra = a.head[i] ? 256 : 0;
            const int f = fields[i], layer = f < 0 ? -f - 1 : -1;
            if (f >= fieldsPerFigure || layer >= int(a.layers.size()))
                throw runtime_error("A triangle of an actor has no field");
            const int part = !casts      ? 15
                             : a.hand[i] ? std::min<int>(a.hand[i], 14)
                             : onFace    ? 16 + index % 239
                                         : 0;
            const Corner corners[3] = {corner(v[0], onFace), corner(v[1], onFace), corner(v[2], onFace)};
            const int own = layer < 0 ? f : painted(layer, corners);
            // Folds of a face can show a side that no camera of the film saw, deep inside the egg. A table
            // that calls it cloth is wrong.
            const V deepIn = (corners[0].m.rest + corners[1].m.rest + corners[2].m.rest) / 3 - middle;
            const bool inside = !o.drawn && wrapped && onFace && skin >= 0 && a.group[size_t(own)] == cloth &&
                                length(V{deepIn.x / radii.x, deepIn.y / radii.y, deepIn.z / radii.z}) < .75f;
            const int material = t.base + (inside ? skin : f < 0 ? fieldsPerFigure + layer : f);
            auto put = [&](const Corner* c, bool shared) {
                const V centre = (c[0].m.rest + c[1].m.rest + c[2].m.rest) / 3;
                const bool nearNeck =
                    !jaw.empty() &&
                    (a.head[i] || onFace || (std::abs(centre.x) < .1f && centre.z > jaw.back() - .05f));
                if (nearNeck) {
                    std::vector<Corner> whole{c[0], c[1], c[2]};
                    float most = -1;
                    for (auto& q : whole)
                        most = std::max(most, q.cut = below(q.m.rest));
                    // Skin under the jaw is one patch of shade. The table may name cloth there, where no
                    // camera of the film ever looked.
                    const bool isSkin = own == skin, wrong = a.group[size_t(own)] == cloth &&
                                                             centre.z < jaw.front() && (a.head[i] || onFace);
                    if (most > 0 && (isSkin || wrong || onFace)) {
                        b.fan(clip(whole, true), material, part);
                        auto under = clip(whole, false);
                        // Takes away what lies past a plane at rest. The shade ends on two of them.
                        auto past = [&](float sign, float y, int other) {
                            for (auto& q : under)
                                q.cut = sign * (q.m.rest.y - y);
                            b.fan(clip(under, false), other, part);
                            under = clip(under, true);
                        };
                        const int bare = wrong ? t.base + skin : material;
                        past(1, .115f, material);
                        for (auto& q : under)
                            q.m.over = 0;
                        if (above && (isSkin || wrong)) {
                            past(-1, -.075f, bare);
                            for (auto& q : under)
                                q.cut = deep + wider * std::max(0.f, .05f - std::abs(q.m.rest.x)) -
                                        below(q.m.rest);
                            b.fan(clip(under, false), t.base + neck, part);
                            under = clip(under, true);
                        }
                        b.fan(under, bare, part);
                        return;
                    }
                }
                u32 id[3];
                for (int k = 0; k < 3; ++k) {
                    u32 single = ~0u;
                    u32& known = !shared || (onFace && !wrapped) ? single
                                 : onFace                        ? masked[v[k]]
                                                                 : plain[v[k]];
                    if (known == ~0u)
                        known = b.add(c[k].v, c[k].m, shared ? v[k] : ~0u);
                    id[k] = known;
                }
                b.face(id[0], id[1], id[2], material, part);
            };
            // The part of the skin that is lit from the side of the viewer ends on two planes at rest. The
            // triangles are cut there, or the patch of light would have teeth.
            auto lit = [&](V r) { return r.z > frontalFrom && r.y < .075f; };
            if (!frontal || own != skin ||
                !(lit(corners[0].m.rest) || lit(corners[1].m.rest) || lit(corners[2].m.rest))) {
                put(corners, true);
                continue;
            }
            auto each = [&](const std::vector<Corner>& piece, bool turned) {
                for (size_t k = 2; k < piece.size(); ++k) {
                    Corner c[3] = {piece[0], piece[k - 1], piece[k]};
                    if (turned)
                        for (auto& q : c)
                            q.v.n = facing(q.m.rest, q.v.n);
                    put(c, false);
                }
            };
            std::vector<Corner> whole(corners, corners + 3);
            for (auto& q : whole)
                q.cut = frontalFrom - q.m.rest.z;
            each(clip(whole, false), false);
            auto upper = clip(whole, true);
            for (auto& q : upper)
                q.cut = q.m.rest.y - .075f;
            each(clip(upper, false), false);
            each(clip(upper, true), true);
        }
        b.extra = 0;
        if (ob.has("brwi") && ob.at("brwi").type == Json::Text)
            brows(b, t, index, eye, head, round);
        InkPose& ink = *m.ink;
        if (info.has("kreski_dloni") && a.file.has("kreski_dloni.punkty"))
            strokes(ink, a, at, eye);
        // The eyes come with the drawing of the face: on its map, or in the view of the camera of the film.
        std::vector<const Json*> looks;
        if (wrapped)
            looks.push_back(&ob.at("twarz").at(ob.at("twarz_film").text("twarz_film")));
        else if (ob.has("widoki") && ob.at("widoki").type == Json::List)
            for (const auto& set : ob.at("widoki").list)
                for (const auto& j : list(set.at("L"), "widoki"))
                    if (j.at("nazwa").text("nazwa") == "film")
                        looks.push_back(&j);
        for (const Json* look : looks) {
            if (look->has("rumien"))
                for (const auto& e : list(look->at("rumien"), "rumien")) {
                    const auto& v = list(e, "rumien", 5);
                    InkEye g;
                    g.at = head(vec(e, "rumien"));
                    g.radius = float(number(v[3], "rumien"));
                    g.strength = float(number(v[4], "rumien"));
                    g.color = {-.02f, .34f, .36f};
                    size_t n = 0;
                    for (auto name : {"skora", "zarost", "poblask", "piegi"})
                        if (a.field(name) >= 0)
                            g.materials[n++] = t.base + a.field(name);
                    ink.blushes.push_back(g);
                }
            if (look->has("oczy") && info.has("blask") && info.at("blask").type != Json::Null)
                for (const auto& e : list(look->at("oczy"), "oczy")) {
                    const auto& v = list(e, "oczy", 5);
                    InkEye g;
                    g.at = head(vec(e, "oczy"));
                    g.radius = float(number(v[3], "oczy"));
                    g.open = float(number(v[4], "oczy"));
                    g.color = color(info.at("blask"), "blask");
                    g.strength = real(ob, "blask", 1);
                    size_t n = 0;
                    const auto lets = [&](const string& name) {
                        const int f = a.field(name) < 0 ? -1 : t.base + a.field(name);
                        if (f >= 0 && n < g.materials.size() &&
                            std::find(g.materials.begin(), g.materials.end(), f) == g.materials.end())
                            g.materials[n++] = f;
                    };
                    for (auto name : {"teczowka", "teczowka2", "zrenica", "blik", "bialko"})
                        lets(name);
                    for (const auto& name : list(info.at("swieci"), "swieci"))
                        lets(name.text("swieci"));
                    ink.eyes.push_back(g);
                }
        }
    }
    // Brows are drawn on the skin, but a lock of hair in front of the forehead does not hide them. They
    // move a little towards the eye along its rays, which changes nothing about their outline.
    template <class F>
    void brows(Build& b, const Thing& t, int index, const Camera& eye, const Place& head, F round) {
        const Actor& a = *t.actor;
        const int brow = a.field("brwi"), light = a.field("x21"), last = 13;
        const auto p = shot.get<float>(t.ob->at("brwi").text("brwi"), {2, -1, 3});
        const int n = int(p.shape[1]), m = n - last;
        if (brow < 0 || m < 3)
            return;
        auto put = [&](V h) {
            Corner c;
            c.m.rest = h;
            c.v.n = round(h, head.normal({0, -1, 0}));
            const V at = head(h), way = eye.eye - at;
            c.v.p = at + way * std::min(.5f, (o.drawn ? .012f : .002f) / std::max(.02f, length(way)));
            return c;
        };
        for (int side = 0; side < 2; ++side) {
            auto point = [&](int i) {
                const float* q = p.data + 3 * (side * n + i);
                return V{q[0], q[1], q[2]};
            };
            std::vector<std::array<float, 2>> outline;
            std::vector<Corner> c;
            for (int i = 0; i < m; ++i) {
                outline.push_back({point(i).x, point(i).z});
                c.push_back(put(point(i)));
            }
            auto shown = [&](const Corner& q) { return dot(q.v.n, eye.eye - q.v.p) > 0; };
            for (const auto& e : ears(outline))
                if (shown(c[e[0]]) && shown(c[e[1]]) && shown(c[e[2]]))
                    b.fan({c[e[0]], c[e[1]], c[e[2]]}, t.base + brow, 16 + index % 239);
            if (light < 0)
                continue;
            // A thin line of light along the lower edge.
            const float width = std::max(.0014f, 1.5f / eye.perMetre(c[0].v.p));
            for (int i = 0; i + 1 < last; ++i) {
                std::vector<Corner> strip;
                for (const auto& [k, top] : {std::pair{i, true}, {i + 1, true}, {i + 1, false}, {i, false}}) {
                    const float up = std::pow(std::sin(pi * (.04f + .92f * float(k) / 12)), .7f) * width;
                    Corner q = put(point(m + k) + V{0, 0, top ? up : -.0002f});
                    q.v.p = q.v.p + (eye.eye - q.v.p) * (.0005f / std::max(.02f, length(eye.eye - q.v.p)));
                    strip.push_back(q);
                }
                if (shown(strip[0]) && shown(strip[1]))
                    b.fan(strip, t.base + light, 16 + index % 239);
            }
        }
    }
    // Folds of fingers and tendons: strokes that hang on triangles of the mesh. They come and go with the
    // size of the hand in the frame and with the angle of the skin.
    void strokes(InkPose& ink, const Actor& a, const std::vector<V>& at, const Camera& eye) {
        const auto points = a.file.get<u32>("kreski_dloni.punkty", {-1, 3});
        const auto weights = a.file.get<float>("kreski_dloni.wagi", {int(points.shape[0]), 3});
        const float sign = real(a.file.info, "znak_n", 1), line = real(item("sceny", 0), "kreska", 1);
        for (const auto& j : list(a.file.info.at("kreski_dloni"), "kreski_dloni")) {
            const auto& s = list(j, "kreski_dloni", 7);
            const bool knuckle = s[0].text("kreski_dloni") == "k";
            const float from = float(number(s[2], "kreski_dloni")),
                        wide = float(number(s[3], "kreski_dloni")),
                        cover = float(number(s[4], "kreski_dloni"));
            const int first = s[5].integer("kreski_dloni", 0, int(points.shape[0])),
                      count = s[6].integer("kreski_dloni", 2, int(points.shape[0]) - first);
            struct Dot {
                V p;
                float half, cover;
                bool shows;
            };
            std::vector<Dot> dots;
            for (int i = 0; i < count; ++i) {
                const u32* v = points.data + 3 * (first + i);
                const float* w = weights.data + 3 * (first + i);
                if (v[0] >= at.size() || v[1] >= at.size() || v[2] >= at.size())
                    throw runtime_error("A stroke of an actor points past its vertices");
                const V A = at[v[0]], B = at[v[1]], C = at[v[2]], p = A * w[0] + B * w[1] + C * w[2],
                        n = cross(B - A, C - A), way = eye.eye - p;
                const float scale = eye.perMetre(p), detail = std::clamp((scale - 330) / 900, 0.f, 1.f),
                            l = length(n) * length(way), slope = l > 0 ? sign * dot(n, way) / l : 0,
                            facing = knuckle ? 1.f : std::clamp((slope - .12f) / .25f, 0.f, 1.f);
                const float along = .12f + (3.0216f - .12f) * float(i) / float(count - 1);
                dots.push_back({p,
                                wide * std::clamp(std::sqrt(scale / 1500), .6f, 2.1f) * line *
                                    std::pow(std::sin(along), .6f) * facing,
                                cover * std::min(1.f, (detail - from) * 6 + .35f),
                                detail > 0 && from <= detail});
            }
            for (size_t i = 0; i + 1 < dots.size(); ++i)
                if (dots[i].shows && dots[i + 1].shows)
                    ink.pens.push_back({dots[i].p, dots[i + 1].p, dots[i].half, dots[i + 1].half,
                                        std::max(0.f, dots[i].cover), knuckle ? .007f : .0035f});
        }
    }
    void prop(Moment& m, Thing& t, int index) {
        const Json& ob = *t.ob;
        const string name = ob.at("siatka").text("siatka");
        auto [it, fresh] = solids.try_emplace(name);
        Solid& s = it->second;
        if (fresh) {
            s.p = shot.get<float>(name + ".P", {-1, 3});
            s.n = shot.get<float>(name + ".N", {int(s.p.shape[0]), 3});
            s.t = shot.get<u32>(name + ".T", {-1, 3});
            if (shot.has(name + ".pole"))
                s.field = shot.get<u8>(name + ".pole", {int(s.t.shape[0])});
            for (size_t i = 0; i < s.t.count; ++i)
                if (s.t[i] >= s.p.shape[0])
                    throw runtime_error("A triangle of a prop points past its vertices");
        }
        const Place where = place(ob.at("M"), "M");
        Build& b = m.build;
        const u32 base = u32(b.mesh.vertices.size());
        for (size_t i = 0; i < s.p.shape[0]; ++i) {
            const float *q = &s.p[3 * i], *d = &s.n[3 * i];
            const V p{q[0], q[1], q[2]}, n{d[0], d[1], d[2]};
            b.add({where(p), where.normal(n), 0, 0}, {p, 0}, u32(i));
        }
        const int part = truth(ob, "rzuca", true) ? 0 : 15;
        (void)index;
        for (size_t i = 0; i < s.t.shape[0]; ++i) {
            const int f = s.field ? s.field[i] : 0;
            if (f >= fieldsPerFigure)
                throw runtime_error("A prop takes at most 64 fields");
            b.face(base + s.t[3 * i], base + s.t[3 * i + 1], base + s.t[3 * i + 2], t.base + f, part);
        }
    }

  public:
    const std::vector<Json>& cast(int k) const {
        return list(item("chwile", entry("chwila", k)).at("ob"), "ob");
    }
    // A thing with its paint, but without its place.
    Thing describe(const Json& ob) {
        Thing t;
        t.ob = &ob;
        t.base = firstMaterial.at(ob.at("id").text("id"));
        const string kind = ob.at("typ").text("typ");
        const auto tones = shot.get<u8>(ob.at("tony").text("tony"), {-1, 3, 3});
        if (tones.shape[0] > 64)
            throw runtime_error("A thing takes at most 64 fields");
        for (size_t f = 0; f < tones.shape[0]; ++f)
            for (size_t c = 0; c < 3; ++c) {
                const u8* v = &tones.data[9 * f + 3 * c];
                t.tones[f][c] = V{float(v[0]), float(v[1]), float(v[2])} / 255;
            }
        if (kind == "postac") {
            t.actor = &actor(safe(ob.at("aktor").text("aktor")));
            for (const auto& n : list(t.actor->file.info.at("swieci"), "swieci"))
                if (const int f = t.actor->field(n.text("swieci")); f >= 0)
                    t.shines[size_t(f)] = true;
            if (const int f = t.actor->field("blik"); f >= 0)
                t.shines[size_t(f)] = true;
            if (ob.has("twarz") && ob.at("twarz").type == Json::Object)
                t.face = face(ob.at("twarz").at(ob.at("twarz_film").text("twarz_film")),
                              relief(*t.actor, ob.at("aktor").text("aktor"), sheet(ob.at("twarz_uklad"))));
        } else if (kind == "bryla") {
            if (truth(ob, "swieci", false))
                t.shines.assign(64, true);
        } else
            throw runtime_error("Unknown kind of thing " + kind);
        return t;
    }
    Thing firstOf(const Thing& t) { return describe(*firstSeen.at(t.base)); }
    // How many pixels the face of a thing covers at most in this shot, along its longer side.
    float pixels(const Thing& t) const {
        float most = 0, half = 540;
        for (int k = 0; k < frameCount; ++k) {
            const Camera e = camera(k);
            half = e.half;
            for (const auto& ob : cast(k))
                if (ob.has("twarz_uklad") && ob.at("twarz_uklad").type == Json::Object &&
                    firstMaterial.at(ob.at("id").text("id")) == t.base) {
                    const Sheet s = sheet(ob.at("twarz_uklad"));
                    most = std::max(most, e.perMetre(place(ob.at("glowa"), "glowa")(
                                              {0, s.axis - s.radius, (s.low + s.top) / 2})) *
                                              std::max(2 * s.angle * s.radius, s.top - s.low));
                }
        }
        return most * float(o.height) / (2 * half);
    }
    // Figures out of focus: how soft, and whether they stand between the lens and the others. One entry for
    // each kind, in the order in which the film lays them over the picture.
    using Softness = std::pair<float, bool>;
    static Softness softness(const Json& ob) {
        if (!ob.has("warstwa") || ob.at("warstwa").type != Json::Object)
            return {0.f, false};
        return {real(ob.at("warstwa"), "rozm"), truth(ob.at("warstwa"), "przod", false)};
    }
    std::vector<Softness> soft(int k) const {
        std::vector<Softness> out;
        for (const auto& ob : cast(k))
            if (const auto s = softness(ob); s.first > 0 && std::find(out.begin(), out.end(), s) == out.end())
                out.push_back(s);
        return out;
    }
    // Everything that stands in the set in one frame, or only the things of one softness, without the set.
    Moment moment(int k, const Softness* only = nullptr) {
        Moment m;
        const Camera eye = camera(k);
        const Json &scene = item("sceny", entry("scena", k)), &light = item("swiatla", entry("swiatlo", k));
        InkPose& ink = *m.ink;
        if (gallery)
            ink.keep = size_t(o.lean ? 256 : 1536) << 20;
        ink.styles.resize(size_t(materials()));
        ink.drawing = entry("chwila", k);
        ink.shift = eye.shift;
        ink.lamps.push_back(lamp(light, eye.eye + eye.ahead));
        ink.lamps[0].shadows = truth(light, "rzucony", true);
        int index = 0;
        for (const auto& ob : cast(k)) {
            if (o.drawn && softness(ob) != (only ? *only : Softness{0.f, false}))
                continue;
            Thing t = describe(ob);
            const Json& own = item("swiatla", ob.at("swiatlo").integer("swiatlo", 0, 1 << 24));
            const V centre = t.actor ? vec(ob.at("srodek"), "srodek") : place(ob.at("M"), "M").at;
            std::vector<float> weights(4096, t.actor ? 1.f : real(ob, "kreska", .8f));
            if (t.actor)
                for (int i = 0; i < 4096; ++i)
                    weights[size_t(i)] = t.actor->pairs[size_t(i)] / 255.f;
            for (int i = 0; i < 64; ++i)
                weights[size_t(65 * i)] = 0;
            ink.pairs.push_back(std::move(weights));
            InkLamp l = lamp(own, centre);
            l.shadows = ink.lamps[0].shadows && same(own, light);
            t.lamp = int(ink.lamps.size());
            ink.lamps.push_back(l);
            dress(m, t, own, scene, eye.perMetre(centre) * (t.actor ? real(ob, "skala", 1) : 1.f));
            views(ink, t, more(k, ob.at("id").text("id")));
            // The first figure is the one the light is for, and a prop only when nobody is there.
            const bool hero = t.actor && std::none_of(m.things.begin(), m.things.end(),
                                                      [](const Thing& q) { return q.actor != nullptr; });
            if (!index || hero) {
                m.focus = centre;
                m.light = color(own.at("swiatlo"), "swiatlo");
                m.shade = color(own.at("cien"), "cien");
                const Json& deep = own.at("gleboki");
                m.deep = deep.type == Json::Null ? m.shade * .66f : color(deep, "gleboki");
                if (t.actor && t.actor->file.info.has("zastepcza") &&
                    t.actor->file.info.at("zastepcza").type == Json::Object)
                    m.focus = place(ob.at("glowa"),
                                    "glowa")(vec(t.actor->file.info.at("zastepcza").at("srodek"), "srodek"));
            }
            const size_t first = m.build.numbers.size();
            if (t.actor)
                figure(m, t, index, eye, l.key);
            else
                prop(m, t, index);
            const string id = ob.at("id").text("id");
            ink.blocks.push_back({std::hash<string>{}(id), first, m.build.numbers.size() - first});
            for (int f = 0; f < fieldsPerFigure; ++f)
                ink.styles[size_t(t.base + f)].name =
                    1 + int((std::hash<string>{}(id) % 499 * fieldsPerFigure + size_t(f)) % 32767);
            m.things.push_back(std::move(t));
            ++index;
        }
        ink.marks = m.build.marks;
        ink.parts = m.build.parts;
        ink.numbers = m.build.numbers;
        ink.steady = real(scene, "spokoj", 0) > 0;
        ink.thin = std::clamp(real(scene, "kreska_min", 0), 0.f, 1.f);
        if (ink.steady)
            ink.thin = std::max(ink.thin, .55f);
        ink.shot = std::hash<string>{}(shot.info.get("ujecie", "") + " " + o.track);
        ink.line = real(scene, "kreska") * real(scene, "gruba");
        ink.shortest = real(scene, "min_kreska", 0);
        ink.frame = filmFrame(k);
        ink.press =
            11 + unsigned(filmFrame(k) / 2 % 3); // a drawing lasts two frames, and three grids take turns
        ink.bloom = real(scene, "poswiata");
        ink.bloomFrom = real(scene, "prog_poswiaty");
        ink.grain = real(scene, "ziarno");
        ink.vignette = real(scene, "winieta");
        ink.time = float(k) / 24;
        if (!only)
            paintSet(k, eye, ink);
        return m;
    }

  private:
    // The place of one frame, with the lamps, the sky and the air of that very moment.
    struct Site {
        const Json *place, *side, *change = nullptr;
        const Json* at(const Json& own, const char* key) const {
            const Json& from = change && change->has(key) ? *change : own;
            const Json* j = from.has(key) ? &from.at(key) : nullptr;
            return j && j->type != Json::Null ? j : nullptr;
        }
        const Json* lamps() const { return at(*side, "lampy"); }
        const Json* mist() const { return at(*side, "mgla"); }
        const Json* sky() const { return at(*place, "niebo"); }
        const Json* moon() const { return at(*place, "ksiezyc"); }
        const Json* storm() const { return at(*place, "burza"); }
    };
    Site site(int k) const {
        Site s;
        s.place = &item("miejsca", entry("miejsce", k));
        s.side = &list(s.place->at("strony"), "strony", 1)[0]; // the first side is the one of the film
        if (track->has("zmiana")) {
            const int n = list(track->at("zmiana"), "zmiana").at(size_t(k)).integer("zmiana", -1, 1 << 24);
            if (n >= 0)
                s.change = &item("zmiany", n);
        }
        return s;
    }
    std::vector<int> works(int k) const {
        std::vector<int> out;
        for (const auto& n : list(item("listy", entry("prace", k)), "listy"))
            out.push_back(n.integer("listy", 0, 1 << 24));
        return out;
    }
    InkCard card(const Json& j, V eye) const {
        InkCard c;
        c.at = vec(j.at("O"), "O");
        c.right = vec(j.at("U"), "U");
        c.up = vec(j.at("V"), "V");
        if (truth(j, "stoi", false)) { // turns towards the camera around its upright axis
            const V way{eye.x - c.at.x, eye.y - c.at.y, 0};
            if (square(way) > 1e-8f)
                c.right = unit(cross({0, 0, 1}, way));
        }
        const auto& box = list(j.at("B"), "B", 4);
        for (size_t i = 0; i < 4; ++i)
            c.box[i] = float(number(box[i], "B"));
        if (j.has("C") && j.at("C").type == Json::List)
            for (size_t i = 0; i < 4; ++i)
                c.part[i] = float(number(list(j.at("C"), "C", 4)[i], "C"));
        c.tint = vec(j.at("ton"), "ton");
        c.cover = real(j, "kr");
        c.slack = real(j, "tol");
        c.solid = truth(j, "pisz", true);
        return c;
    }
    // Smallest depth of a card inside the frame, or 0 when it is outside.
    float nearest(const InkCard& c, const Camera& e) const {
        struct P {
            float x, y, z;
        };
        std::vector<P> p, q;
        for (const auto& [i, j] : {std::pair{0, 2}, {1, 2}, {1, 3}, {0, 3}}) {
            auto edge = [&](int n) {
                return n & 1 ? std::min(c.box[size_t(n)], c.part[size_t(n)])
                             : std::max(c.box[size_t(n)], c.part[size_t(n)]);
            };
            const V d = c.at + c.right * edge(i) + c.up * edge(j) - e.eye;
            p.push_back(
                {dot(d, e.right) / (e.tangent * o.aspect), dot(d, e.up) / e.tangent, dot(d, e.ahead)});
            p.back().x += 2 * e.shift[0] / o.aspect * p.back().z;
            p.back().y += 2 * e.shift[1] * p.back().z;
        }
        for (int plane = 0; plane < 5; ++plane) {
            auto side = [&](const P& a) {
                return plane == 0   ? a.z - .05f
                       : plane == 1 ? a.z * 1.02f - a.x
                       : plane == 2 ? a.z * 1.02f + a.x
                       : plane == 3 ? a.z * 1.02f - a.y
                                    : a.z * 1.02f + a.y;
            };
            q.clear();
            for (size_t i = 0; i < p.size(); ++i) {
                const P &a = p[i], &b = p[(i + 1) % p.size()];
                const float s = side(a), t = side(b);
                if (s >= 0)
                    q.push_back(a);
                if ((s >= 0) != (t >= 0)) {
                    const float f = s / (s - t);
                    q.push_back({a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f});
                }
            }
            p.swap(q);
        }
        if (p.size() < 3)
            return 0;
        float z = 1e30f;
        for (const auto& a : p)
            z = std::min(z, a.z);
        return z;
    }
    std::map<string, float> wanted; // samples per metre that the asked frames need of a painting
    std::vector<std::pair<const Json*, InkCard>> shown(int k, const Camera& e) const {
        std::vector<std::pair<const Json*, InkCard>> out;
        const Site s = site(k);
        for (const auto& n : list(s.side->at("kulisy"), "kulisy")) {
            const Json& j = item("kulisy", n.integer("kulisy", 0, 1 << 24));
            InkCard c = card(j, e.eye);
            if (c.cover > .002f && nearest(c, e) > 0)
                out.emplace_back(&j, c);
        }
        return out;
    }
    // Cards the film lays over the finished picture, hidden only by what stands closer.
    static bool isLate(const Json& work) {
        const string op = work.at("op").text("op");
        return op == "_przed_wiele.w" || op == "_przed.w" || op == "naklej.w";
    }
    std::vector<std::pair<const Json*, InkCard>> late(int k, const Camera& e) const {
        std::vector<std::pair<const Json*, InkCard>> out;
        auto add = [&](const Json& n) {
            const Json& j = item("kulisy", n.at("kulisa").integer("kulisa", 0, 1 << 24));
            InkCard c = card(j, e.eye);
            c.late = true;
            if (c.cover > .002f && nearest(c, e) > 0)
                out.emplace_back(&j, c);
        };
        for (int n : works(k))
            if (const Json& j = item("prace", n); isLate(j)) {
                if (j.at("param").has("q"))
                    add(j.at("param").at("q"));
                else
                    for (const auto& q : list(j.at("param").at("L"), "L"))
                        add(q);
            }
        return out;
    }
    void want(int k) {
        const Camera e = camera(k);
        auto all = shown(k, e);
        if (o.drawn)
            for (auto& q : late(k, e))
                all.push_back(q);
        for (const auto& [j, c] : all) {
            float& w = wanted[j->at("id").text("id")];
            w = std::max(w, float(o.height) * .5f / e.tangent / nearest(c, e));
        }
        if (o.drawn && stone(k, shown(k, e)))
            for (const auto& [j, c] : upsideDown(k, e)) {
                float& w = wanted[j->at("id").text("id")];
                w = std::max(w, float(o.height) * .25f / e.tangent / nearest(c, e));
            }
        if (o.drawn)
            for (int n : works(k))
                if (const Json& j = item("prace", n); j.at("op").text("op") == "odbicie")
                    for (const auto& [q, c] :
                         upsideDown(j.at("param").at("odbite"), real(j.at("param"), "poziom"), e)) {
                        float& w = wanted[q->at("id").text("id")];
                        w = std::max(w, float(o.height) * .25f / e.tangent / nearest(c, e));
                    }
    }
    // Lamps can trace only a set that stands still. It is put together from the whole shot: every card that
    // some frame shows, the way it is in the frame closest to the middle.
    using Name = std::pair<string, int>; // a painting and which of its cards
    std::vector<std::pair<Name, const Json*>> settled;
    std::vector<std::pair<Name, const Json*>> named(int k) const {
        std::vector<std::pair<Name, const Json*>> out;
        std::map<string, int> count;
        const auto here = site(k);
        const Json& cards = here.side->at("kulisy");
        for (const auto& n : list(cards, "kulisy")) {
            const Json& j = item("kulisy", n.integer("kulisy", 0, 1 << 24));
            const string& id = j.at("id").text("id");
            out.push_back({{id, count[id]++}, &j});
        }
        return out;
    }
    bool shows(const Json& j, const Camera& e) const {
        const InkCard c = card(j, e.eye);
        return c.cover > .002f && nearest(c, e) > 0;
    }
    void settle() {
        for (int i = 0; i < frameCount; ++i) {
            const int k = frameCount / 2 + (i & 1 ? -(i + 1) / 2 : i / 2);
            const Camera e = camera(k);
            size_t at = 0;
            for (const auto& c : named(k)) {
                const auto known = std::find_if(settled.begin(), settled.end(),
                                                [&](const auto& q) { return q.first == c.first; });
                if (known != settled.end())
                    at = size_t(known - settled.begin()) + 1;
                else if (shows(*c.second, e))
                    settled.insert(settled.begin() + std::ptrdiff_t(at++), c);
            }
        }
    }
    PicturePtr painting(const string& id, std::array<float, 4>& extent) {
        Json own; // a film paints its cards while it goes, so there each of them comes with its own notes
        if (gallery)
            own = Json::parse(readFile(root / "plotna" / fs::u8path(safe(id) + ".json")), 64);
        else if (cards.type == Json::Null)
            cards = Json::parse(readFile(root / "plotna.json"), 64);
        const Json& j = gallery ? own : cards.at(safe(id));
        const auto& w = list(j.at("W"), "W", 4);
        for (size_t i = 0; i < 4; ++i)
            extent[i] = float(number(w[i], "W"));
        const auto need = wanted.find(id);
        const float wide = extent[1] - extent[0], least = need == wanted.end() ? 0 : need->second;
        auto& p = pictures["card:" + id];
        if (p)
            return p;
        std::shared_ptr<Gallery::Slot> slot;
        std::unique_lock<std::mutex> busy;
        if (gallery) {
            slot = gallery->slot(id);
            busy = std::unique_lock<std::mutex>(slot->busy);
            if (auto known = slot->picture.lock();
                known && (slot->full || float(known->width) / std::max(1e-6f, wide) >= 2 * least))
                return p = known;
        }
        fs::path file = root / "plotna" / fs::u8path(id + ".webp");
        if (!fs::exists(file))
            file.replace_extension(".png");
        const string bytes = readFile(file);
        Picture all = decode({bytes.begin(), bytes.end()}, id);
        for (size_t i = 0; i < all.rgba.size(); i += 4)
            for (size_t c = 0; c < 3; ++c)
                all.rgba[i + c] = u8((all.rgba[i + c] * all.rgba[i + 3] + 127) / 255);
        // A street of paintings in full size fills the memory of a card. Two samples to a pixel are enough.
        const float dense = float(all.width) / std::max(1e-6f, wide);
        bool full = true;
        if (need != wanted.end())
            for (float have = dense; have > 4 * least && all.width > 8 && all.height > 8; have /= 2) {
                all = half(all);
                full = false;
            }
        all.passing = bool(slot);
        p = std::make_shared<Picture>(std::move(all));
        if (slot) {
            slot->picture = p;
            slot->full = full;
        }
        return p;
    }
    static Picture half(const Picture& a) {
        Picture b;
        b.width = (a.width + 1) / 2;
        b.height = (a.height + 1) / 2;
        b.rgba.resize(size_t(b.width) * size_t(b.height) * 4);
        for (int y = 0; y < b.height; ++y)
            for (int x = 0; x < b.width; ++x)
                for (int c = 0; c < 4; ++c) {
                    int sum = 2;
                    for (int i = 0; i < 4; ++i) {
                        const int u = std::min(a.width - 1, 2 * x + (i & 1)),
                                  v = std::min(a.height - 1, 2 * y + (i >> 1));
                        sum += a.rgba[4 * (size_t(v) * size_t(a.width) + size_t(u)) + size_t(c)];
                    }
                    b.rgba[4 * (size_t(y) * size_t(b.width) + size_t(x)) + size_t(c)] = u8(sum / 4);
                }
        return b;
    }
    // The stone under water, when a card of that height is in the frame. The record says which cards the
    // water shows and between which lines drops fall. Their paintings are half as sharp as in the frame
    // itself.
    static constexpr int dropCount = 170;
    static float hash(u32 i, u32 j, u32 s) {
        u32 n = i * 374761393u + j * 668265263u + s * 1274126177u;
        n = (n ^ (n >> 13)) * 1274126177u;
        n = (n ^ (n >> 16)) * 2246822519u;
        return float((n ^ (n >> 15)) & 0xffffff) / 16777216;
    }
    const Json* stone(int k, const std::vector<std::pair<const Json*, InkCard>>& cards_) const {
        const Json* work = nullptr;
        for (int n : works(k))
            if (item("prace", n).at("op").text("op") == "mokry_bruk")
                work = &item("prace", n);
        const Json& where = *site(k).place;
        if (!work || !where.has("bruk") || !where.has("poziomy") || real(where, "mokro", 0) <= 0)
            return nullptr;
        for (const auto& [j, c] : cards_)
            if (std::abs(cross(c.right, c.up).z) > .99f)
                for (const auto& h : list(where.at("poziomy"), "poziomy"))
                    if (std::abs(c.at.z - float(number(h, "poziomy"))) < .012f)
                        return work;
        return nullptr;
    }
    std::vector<std::pair<const Json*, InkCard>> upsideDown(int k, const Camera& e) const {
        const Json& where = *site(k).place;
        return upsideDown(where.at("bruk").at("odbite"),
                          float(number(list(where.at("poziomy"), "poziomy").at(0), "poziomy")), e);
    }
    std::vector<std::pair<const Json*, InkCard>> upsideDown(const Json& cards_, float level,
                                                            const Camera& e) const {
        std::vector<std::pair<const Json*, InkCard>> out;
        for (const auto& n : list(cards_, "odbite")) {
            const Json& j = item("kulisy", n.integer("odbite", 0, 1 << 24));
            InkCard c = card(j, e.eye);
            c.at.z = 2 * level - c.at.z;
            c.right.z = -c.right.z;
            c.up.z = -c.up.z;
            if (c.cover > .002f && nearest(c, e) > 0)
                out.emplace_back(&j, c);
        }
        return out;
    }
    void soak(int k, const Camera& e, const Json& work, InkPose& ink) {
        const Json &where = *site(k).place, &p = work.at("param");
        InkWet& w = ink.wet;
        for (const auto& h : list(where.at("poziomy"), "poziomy"))
            w.floors.push_back(float(number(h, "poziomy")));
        if (w.floors.size() > 4)
            throw runtime_error("A wet place has more than four floors");
        const float rain = real(where, "mokro"), level = w.floors[0];
        w.below = real(where, "mokro_do", 99);
        w.strength = rain * real(p, "sila", 1);
        w.puddle = {1.1f, -5.95f, 2.3f, 1.05f};
        if (where.has("kaluza") && where.at("kaluza").type == Json::Object) {
            size_t i = 0;
            for (auto key : {"x", "y", "rx", "ry"})
                w.puddle[i++] = real(where.at("kaluza"), key);
        }
        w.sky = ink.middle * .8f;
        w.edge = ink.horizon;
        for (auto& [j, c] : upsideDown(k, e)) {
            InkCard q = c;
            q.picture = painting(j->at("id").text("id"), q.extent);
            w.cards.push_back(q);
        }
        w.halos = ink.halos;
        for (auto& l : w.halos) {
            l.at.z = 2 * level - l.at.z;
            l.open = -1;
        }
        if (rain <= .5f || !where.at("bruk").has("krople"))
            return;
        const auto& strip = list(where.at("bruk").at("krople"), "krople", 2);
        const double from = number(strip[0], "krople"), to = number(strip[1], "krople"),
                     now = p.has("czas") && p.at("czas").type == Json::Number ? number(p.at("czas"), "czas")
                                                                              : double(k) / 24;
        const size_t n = size_t(dropCount * rain);
        Numbers draw(5);
        std::vector<double> x(n), y(n), phase(n), life(n);
        for (auto& v : x)
            v = -9 + 18 * draw();
        for (auto& v : y)
            v = from + (to - from) * draw();
        for (auto& v : phase)
            v = draw();
        for (auto& v : life)
            v = .45 + .3 * draw();
        for (size_t i = 0; i < n; ++i) {
            const double turn = now / life[i] + phase[i], whole = std::floor(turn);
            const u32 at = u32(std::int64_t(whole));
            w.drops.push_back({{float(x[i]) + 2 * (hash(u32(i), at, 9) - .5f),
                                float(y[i]) + 1.6f * (hash(u32(i), at, 10) - .5f), level},
                               float(turn - whole)});
        }
    }
    void survey(const Actor& a, const string& name) {
        static const std::set<string> known{
            "id",    "nazwa",  "skala",      "kosci",        "rodzice",   "pola",         "nazwy_pol",
            "grupy", "grupa",  "wersji_pol", "wyspa_twarzy", "uprosc",    "barwy",        "miny",
            "rim",   "swieci", "skoki",      "blask",        "zastepcza", "kreski_dloni", "znak_n",
            "spis",  "malarz", "aktor",      "krawedz"},
            neck{"zuchwa", "ile", "kula", "dol", "od_przodu"};
        const Json& info = a.file.info;
        for (const auto& [key, value] : info.fields)
            if (!known.count(key) && value.type != Json::Null)
                unknown(name + "." + key);
        if (o.drawn && real(info, "uprosc", 0) > 0)
            unknown(name + ".uprosc: small patches of paint stay");
        if (!info.has("malarz") || info.at("malarz").type != Json::Object)
            return;
        for (const auto& [key, value] : info.at("malarz").fields) {
            if (key == "przed") // numbers for stan.lokiec, which has a name of its own
                continue;
            if (key != "szyja" && value.type != Json::Null)
                unknown(name + ".malarz." + key);
            else if (value.type == Json::Object)
                for (const auto& [part, number] : value.fields)
                    if (!neck.count(part) && number.type != Json::Null)
                        unknown(name + ".malarz.szyja." + part);
        }
    }
    static bool known(const Json& work) {
        const string op = work.at("op").text("op");
        if (op == "bryly" || op == "swiatla" || op == "lampa" || op == "snop_w" || op == "nakladka" ||
            op == "odbicie" || op == "swieci_karty" || op == "blask" || op == "niebo" || op == "szyba" ||
            op == "lustro" || op == "pas" || op == "rozjasnij")
            return true;
        const Json& p = work.at("param");
        if (op == "cienie" || op == "rzutnik") // with the map of what the lamp sees
            return p.has("maska") && p.at("maska").type == Json::Text;
        if (op == "oswietl")
            return p.has("ciemno") && (!p.has("gdzie") || p.at("gdzie").type == Json::Null);
        // The second name only keeps the depth for the cards of the first one.
        return isLate(work) || op == "_przed_wiele.<lambda>" || op == "_przed.<lambda>" ||
               op == "naklej.<lambda>" ||
               (op == "plama_za" && work.at("param").at("gdzie").type == Json::Null) || isSheet(work);
    }
    static bool isSheet(const Json& work) {
        return work.at("op").text("op") == "obraz" && work.get("faza", "") == "przod" &&
               work.at("param").has("obraz");
    }
    // Every name in a frame that the reader has to understand.
    void survey(int k) {
        static const std::set<string> figures{
            "typ",     "aktor",  "id",     "odk",        "pola",        "M",         "M8",
            "glowa",   "srodek", "mina",   "skala",      "stan",        "wlasne_sw", "prog",
            "blask",   "kosci",  "ukryte", "konce",      "tony",        "twarz",     "rzuca",
            "swiatlo", "swieci", "brwi",   "twarz_film", "twarz_uklad", "dokladne",  "warstwa"},
            props{"typ",   "id",     "klucz",  "trzyma", "siatka", "M",       "M8",     "wlasne_sw",
                  "rzuca", "kreska", "swieci", "pol",    "tony",   "swiatlo", "warstwa"};
        for (const auto& ob : cast(k)) {
            const bool figure = ob.at("typ").text("typ") == "postac";
            for (const auto& [key, value] : ob.fields)
                if (!(figure ? figures : props).count(key) && value.type != Json::Null &&
                    !(key == "widoki" && o.drawn))
                    unknown(ob.at("id").text("id") + "." + key);
            // Numbers for paint that the recording engine works out from rules of its own.
            std::set<string> done;
            if (const Json* extra = more(k, ob.at("id").text("id")); extra && o.drawn)
                for (const auto& n : list(extra->at("zastepuje"), "zastepuje"))
                    done.insert(n.text("zastepuje"));
            if (figure && ob.has("stan") && ob.at("stan").type == Json::Object)
                for (const auto& [key, value] : ob.at("stan").fields)
                    if (!done.count(key) && value.type != Json::Null &&
                        !(value.type == Json::List && value.list.empty()))
                        unknown(ob.at("id").text("id") + ".stan." + key);
        }
        for (const auto& ob : cast(k))
            if (ob.at("typ").text("typ") == "postac")
                survey(actor(safe(ob.at("aktor").text("aktor"))), ob.at("aktor").text("aktor"));
        for (int n : works(k)) {
            const Json& j = item("prace", n);
            const string op = j.at("op").text("op");
            if (op == "Plan.do.tlo" || op == "Plan.do.<lambda>" || op == "Plan.do.zaslon" || op == "rozmyj" ||
                op == "przygas.f" || op == "przycisz_czerwien.f" || (o.drawn && known(j)) ||
                (op == "mokry_bruk" && (site(k).place->has("bruk") || !stone(k, shown(k, camera(k))))))
                continue;
            unknown(j.get("faza", "?") + " " + op);
        }
        if (site(k).storm())
            unknown("burza");
        // The smoothing of tones and the way strokes cover are part of the shaders. A record that wants
        // others would come out different.
        if (o.drawn)
            for (const auto& [key, built] : {std::pair{"krag", 7.}, {"kryje_kreska", .92}, {"bias", .012}})
                if (const Json& look = item("sceny", entry("scena", k));
                    std::abs(real(look, key, built) - built) > 1e-6)
                    unknown(string("sceny.") + key + "=" + look.at(key).dump());
        if (!o.drawn)
            for (const auto& [name, j] : named(k))
                for (const auto& [known, still] : settled)
                    if (known == name && j != still)
                        for (auto key : {"O", "U", "V", "B", "ton", "kr"})
                            if (j->at(key).dump() != still->at(key).dump()) {
                                unknown("a set that changes: " + name.first);
                                break;
                            }
    }
    void paintCards(int k, const Camera& eye, InkPose& ink) {
        for (auto& [j, c] : shown(k, eye)) {
            InkCard q = c;
            q.picture = painting(j->at("id").text("id"), q.extent);
            ink.cards.push_back(q);
        }
        if (o.drawn)
            for (auto& [j, c] : late(k, eye)) {
                InkCard q = c;
                q.picture = painting(j->at("id").text("id"), q.extent);
                ink.cards.push_back(q);
            }
    }

  public:
    // The set of the traced paths, seen from the middle of the shot. Returns that place.
    V paintStill(InkPose& ink) {
        const Camera eye = camera(frameCount / 2);
        paintAir(frameCount / 2, ink);
        for (const auto& [name, j] : settled) {
            InkCard c = card(*j, eye.eye);
            c.picture = painting(name.first, c.extent);
            ink.cards.push_back(c);
        }
        return eye.eye;
    }
    void paintSet(int k, const Camera& eye, InkPose& ink) {
        paintCards(k, eye, ink);
        paintAir(k, ink);
        if (const Json* work = o.drawn ? stone(k, shown(k, eye)) : nullptr)
            soak(k, eye, *work, ink);
    }

  private:
  public:
    static InkGroundPtr groundFrom(const Blob& from, const Json& j) {
        const auto& q = list(j, "mapy", 4);
        const auto t = from.get<u8>(q[0].text("mapy"), {-1, -1});
        auto s = std::make_shared<InkGround>();
        s->height = t.shape.at(0);
        s->width = t.shape.at(1);
        s->x = float(number(q[1], "mapy"));
        s->y = float(number(q[2], "mapy"));
        s->cell = float(number(q[3], "mapy"));
        if (s->width < 1 || s->height < 1 || s->width > 16384 || s->height > 16384 || !(s->cell > 0))
            throw runtime_error("The map of a floor is broken");
        s->cover.assign(t.data, t.data + t.count);
        return s;
    }
    static InkShapePtr shapeFrom(const Blob& from, const string& name) {
        const auto t = from.get<u32>(name, {-1, 14});
        auto s = std::make_shared<InkShape>();
        s->triangles.assign(t.data, t.data + t.count);
        s->low = {1e30f, 1e30f, 1e30f};
        s->high = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i < t.count; i += 14)
            for (size_t c = 0; c < 3; ++c) {
                float q[3];
                std::memcpy(q, &s->triangles[i + 3 * c], sizeof q);
                const V p{q[0], q[1], q[2]};
                s->low = {std::min(s->low.x, p.x), std::min(s->low.y, p.y), std::min(s->low.z, p.z)};
                s->high = {std::max(s->high.x, p.x), std::max(s->high.y, p.y), std::max(s->high.z, p.z)};
            }
        return s;
    }

  private:
    InkShapePtr shapeOf(const string& name) {
        auto& s = bodies[name];
        if (!s && gallery) {
            std::lock_guard<std::mutex> lock(gallery->mu);
            if (const auto i = gallery->shapes.find(name); i != gallery->shapes.end())
                s = i->second;
        }
        if (!s)
            s = shapeFrom(shot, name);
        return s;
    }
    void lampsOf(const Json& p, InkRoom& room) const {
        const auto table = shot.get<float>(p.at("lampy").text("lampy"), {-1, 24});
        room.lamps.resize(table.count / 24);
        if (table.count)
            std::memcpy(room.lamps.data(), table.data, table.count * sizeof(float));
        room.shades.clear();
        if (p.has("przeslony") && p.at("przeslony").type == Json::Text) {
            const auto shades = shot.get<float>(p.at("przeslony").text("przeslony"), {-1, 4});
            room.shades.resize(shades.count / 4);
            if (shades.count)
                std::memcpy(room.shades.data(), shades.data, shades.count * sizeof(float));
        }
        // A lamp names its shades by numbers, and the shader trusts them.
        for (const auto& l : room.lamps) {
            const float most = l[23] > 0 ? l[20] + 2 < float(room.shades.size())
                                               ? l[20] + 3 + room.shades[size_t(std::max(0.f, l[20]))][3]
                                               : 1e9f
                                         : l[20] + l[21] + (l[22] > 0 ? 1.f : 0.f);
            if (!(l[20] >= 0 && l[21] >= 0 && most <= float(room.shades.size())))
                throw runtime_error("A lamp of a recorded set asks for shades that are not there");
        }
    }
    void bodiesOf(const Json& p, InkPose& ink) {
        const auto& names = list(p.at("siatki"), "siatki");
        const auto table = shot.get<float>(p.at("M").text("M"), {int(names.size()), 16});
        InkBodies b;
        for (size_t i = 0; i < names.size(); ++i) {
            InkBody q;
            q.shape = shapeOf(names[i].text("siatki"));
            const float* m = table.data + 16 * i;
            for (size_t r = 0; r < 3; ++r)
                q.rows[r] = {{m[4 * r], m[4 * r + 1], m[4 * r + 2]}, m[4 * r + 3]};
            q.tint = {m[12], m[13], m[14]};
            b.list.push_back(std::move(q));
        }
        b.pen = vec(p.at("kreska"), "kreska");
        b.line = real(p, "gr");
        b.grain = real(p, "ziarno");
        b.ghost = real(p, "duch", 0);
        if (p.has("mgla") && p.at("mgla").type == Json::List) {
            const auto& m = list(p.at("mgla"), "mgla", 5);
            b.mistReach = float(number(m[0], "mgla"));
            b.mistFrom = float(number(m[1], "mgla"));
            b.mist = {float(number(m[2], "mgla")), float(number(m[3], "mgla")), float(number(m[4], "mgla"))};
        }
        if (ink.room.lamps.empty())
            lampsOf(p, ink.room);
        // The bodies of one frame are one drawing, except for the ghosts.
        for (auto& known : ink.bodies)
            if (b.ghost <= 0 && known.ghost <= 0) {
                known.list.insert(known.list.end(), b.list.begin(), b.list.end());
                return;
            }
        ink.bodies.push_back(std::move(b));
    }
    InkGroundPtr groundOf(const string& name) {
        auto& s = grounds[name];
        if (!s && gallery) {
            std::lock_guard<std::mutex> lock(gallery->mu);
            if (const auto i = gallery->grounds.find(name); i != gallery->grounds.end())
                s = i->second;
        }
        if (!s && shot.info.has("mapy"))
            for (const auto& j : list(shot.info.at("mapy"), "mapy"))
                if (list(j, "mapy", 4)[0].text("mapy") == name)
                    s = groundFrom(shot, j);
        if (!s)
            throw runtime_error("The map of a floor is missing: " + name);
        return s;
    }
    static V triple(const Json& j, const char* name, size_t from) {
        const auto& m = list(j, name);
        return {float(number(m.at(from), name)), float(number(m.at(from + 1), name)),
                float(number(m.at(from + 2), name))};
    }
    static std::array<float, 4> four(const Json& j, const char* name) {
        const auto& m = list(j, name, 4);
        std::array<float, 4> r;
        for (size_t i = 0; i < 4; ++i)
            r[i] = float(number(m[i], name));
        return r;
    }
    std::shared_ptr<const InkGlass> glassOf(const Json& p) const {
        auto g = std::make_shared<InkGlass>();
        g->at = vec(p.at("O"), "O");
        g->right = unit(vec(p.at("U"), "U"));
        g->up = unit(vec(p.at("V"), "V"));
        g->box = four(p.at("B"), "B");
        if (!(g->box[1] > g->box[0] && g->box[3] > g->box[2]))
            throw runtime_error("A pane of glass has no size");
        auto way = [](const Json& j, const char* name) {
            std::vector<std::array<float, 2>> out;
            for (const auto& q : list(j, name))
                out.push_back(
                    {float(number(list(q, name, 2)[0], name)), float(number(list(q, name, 2)[1], name))});
            return out;
        };
        for (const auto& q : list(p.at("otwory"), "otwory"))
            g->panes.push_back(way(q, "otwory"));
        g->mist = real(p, "zaparowanie");
        g->streak = real(p, "smuga");
        g->shift = real(p, "smuga_x");
        g->strength = real(p, "sila");
        g->bright = real(p, "lustro_kropel");
        g->scale = real(p, "skala");
        g->tone = vec(p.at("ton"), "ton");
        g->mistColor = vec(p.at("mgielka"), "mgielka");
        g->warm = triple(p.at("blysk"), "blysk", 0);
        g->cold = triple(p.at("blysk"), "blysk", 3);
        auto table = [&](const char* name) {
            std::vector<std::array<float, 6>> out;
            if (p.at(name).type != Json::Text)
                return out;
            const auto t = shot.get<float>(p.at(name).text(name), {-1, 6});
            out.resize(t.count / 6);
            if (t.count)
                std::memcpy(out.data(), t.data, t.count * sizeof(float));
            return out;
        };
        g->drops = table("krople");
        g->trails = table("slady");
        for (const auto& q : list(p.at("para"), "para"))
            g->breaths.push_back(four(q, "para"));
        for (const auto& q : list(p.at("palce"), "palce"))
            g->fingers.push_back({way(q.at("P"), "palce"), real(q, "szer"), real(q, "sila")});
        if (p.has("rysa") && p.at("rysa").type == Json::Text) {
            const auto map = shot.get<u8>(p.at("rysa").text("rysa"), {-1, -1, 3});
            if (map.shape[0] < 2 || map.shape[1] < 2 || map.shape[0] > 4096 || map.shape[1] > 8192)
                throw runtime_error("Unexpected size of a scratch");
            Picture c;
            c.width = int(map.shape[1]);
            c.height = int(map.shape[0]);
            c.rgba.resize(map.count / 3 * 4, 255);
            for (size_t i = 0; i < map.count; ++i)
                c.rgba[i / 3 * 4 + i % 3] = map.data[i];
            c.passing = true;
            g->scratch = std::make_shared<Picture>(std::move(c));
            g->scratchBox = four(p.at("rysa_gdzie"), "rysa_gdzie");
            g->scratchLight = real(p, "rysa_jasno");
        }
        return g;
    }
    std::shared_ptr<const InkCast> castOf(const Json& p) const {
        auto c = std::make_shared<InkCast>();
        const auto cover = shot.get<u8>(p.at("maska").text("maska"), {-1, -1, 4});
        if (cover.shape[0] < 2 || cover.shape[1] < 2 || cover.shape[0] > 8192 || cover.shape[1] > 8192)
            throw runtime_error("Unexpected size of a map before a lamp");
        c->height = int(cover.shape[0]);
        c->width = int(cover.shape[1]);
        c->cover.assign(cover.data, cover.data + cover.count);
        c->eye = vec(p.at("oko"), "oko");
        const auto& rows = list(p.at("R"), "R", 3);
        c->right = vec(rows[0], "R");
        c->up = vec(rows[1], "R");
        c->ahead = vec(rows[2], "R");
        c->scale = real(p, "k");
        for (size_t i = 0; i < 2; ++i) {
            c->corner[i] = float(number(list(p.at("od"), "od", 2)[i], "od"));
            c->whole[i] = float(number(list(p.at("caly"), "caly", 2)[i], "caly"));
            c->middle[i] = float(number(list(p.at("srodek"), "srodek", 2)[i], "srodek"));
        }
        if (p.has("daleko")) {
            const auto away = shot.get<std::uint16_t>(p.at("daleko").text("daleko"), {c->height, c->width});
            c->away.assign(away.data, away.data + away.count);
            c->reach = real(p, "dal");
            c->grows = real(p, "rosnie");
            const V b = vec(p.at("barwa"), "barwa");
            const float much = real(p, "ile");
            c->light = V{1, 1, 1} - (V{1, 1, 1} - b) * much;
        } else {
            c->dark = vec(p.at("ciemno"), "ciemno");
            c->light = vec(p.at("jasno"), "jasno");
            c->nearest = real(p, "zasieg");
            c->fades = real(p, "gasnie");
            c->level = real(p, "na", 0);
        }
        return c;
    }
    void mirrorOf(int k, const Json& p, InkPose& ink) {
        InkMirror m;
        m.level = real(p, "poziom");
        for (auto& [j, c] : upsideDown(p.at("odbite"), m.level, camera(k))) {
            InkCard q = c;
            q.picture = painting(j->at("id").text("id"), q.extent);
            m.cards.push_back(q);
        }
        lightOf(p, m.room);
        if (p.has("swieci") && p.at("swieci").type == Json::List) {
            m.room.shineFrom = float(number(list(p.at("swieci"), "swieci", 2)[0], "swieci"));
            m.room.shineAbove = float(number(list(p.at("swieci"), "swieci", 2)[1], "swieci"));
        }
        m.bodies = real(p, "bryly", 0) > 0;
        m.glow = real(p, "blask", 0);
        m.empty = triple(p.at("niebo"), "niebo", 0);
        for (const auto& l : list(p.at("poswiaty"), "poswiaty")) {
            const auto& v = list(l, "poswiaty", 8);
            InkHalo h{triple(l, "poswiaty", 0), triple(l, "poswiaty", 3), float(number(v[6], "poswiaty")),
                      float(number(v[7], "poswiaty"))};
            h.at.z = 2 * m.level - h.at.z;
            m.halos.push_back(h);
        }
        for (const auto& l : list(p.at("warstwy"), "warstwy")) {
            InkMirror::Sheen s;
            s.strength = real(l, "ile");
            s.streak = real(l, "smuga");
            s.varnish = real(l, "lakier", 0) > 0;
            if (l.has("gdzie") && l.at("gdzie").type == Json::List)
                for (size_t i = 0; i < 4; ++i)
                    s.box[i] = float(number(list(l.at("gdzie"), "gdzie", 4)[i], "gdzie"));
            if (l.has("mapa") && l.at("mapa").type == Json::Text)
                s.where = groundOf(l.at("mapa").text("mapa"));
            m.sheens.push_back(std::move(s));
        }
        ink.mirrors.push_back(std::move(m));
    }
    void lightOf(const Json& p, InkRoom& room) {
        lampsOf(p, room);
        room.lit = true;
        room.ambient = vec(p.at("otoczenie"), "otoczenie");
        room.shoulder = real(p, "ramie");
        if (p.has("wnetrze") && p.at("wnetrze").type == Json::List) {
            room.walled = true;
            for (size_t i = 0; i < 6; ++i)
                room.walls[i] = float(number(list(p.at("wnetrze"), "wnetrze", 6)[i], "wnetrze"));
        }
        if (p.has("ulica") && p.at("ulica").type == Json::List) {
            const auto& u = list(p.at("ulica"), "ulica", 6);
            room.alley = true;
            for (size_t i = 0; i < 3; ++i)
                room.open[i] = float(number(u[i], "ulica"));
            if (room.open[1] - room.open[0] < 1e-3f)
                throw runtime_error("An alley has to end before its street starts");
            room.street = triple(p.at("ulica"), "ulica", 3);
        }
        if (p.has("mgla") && p.at("mgla").type == Json::List) {
            const auto& m = list(p.at("mgla"), "mgla", 5);
            room.mist = {float(number(m[0], "mgla")), float(number(m[1], "mgla")),
                         float(number(m[2], "mgla"))};
            room.mistReach = float(number(m[3], "mgla"));
            room.mistFrom = float(number(m[4], "mgla"));
        }
    }
    void paintAir(int k, InkPose& ink) {
        const Site s = site(k);
        if (const Json* j = s.sky()) {
            const auto& c = list(*j, "niebo", 3);
            ink.zenith = color(c[0], "niebo");
            ink.middle = color(c[1], "niebo");
            ink.horizon = color(c[2], "niebo");
            ink.clouds = .35f;
        }
        if (const Json* j = s.moon()) {
            ink.moon = vec(j->at("P"), "P");
            ink.moonRadius = real(*j, "r");
            ink.moonPhase = real(*j, "faza");
        }
        if (const Json* j = s.mist()) {
            const auto& m = list(*j, "mgla", 3);
            ink.mist = color(m[0], "mgla");
            ink.mistDensity = float(number(m[1], "mgla"));
            ink.mistFrom = float(number(m[2], "mgla"));
        }
        if (const Json* j = s.lamps())
            for (const auto& l : list(*j, "lampy")) {
                const auto& v = list(l, "lampy", 4);
                ink.halos.push_back({vec(v[0], "lampy"), color(v[1], "lampy"), float(number(v[2], "lampy")),
                                     float(number(v[3], "lampy")), false,
                                     v.size() > 4 ? float(number(v[4], "lampy")) : -1});
            }
        for (int n : works(k)) {
            const Json& j = item("prace", n);
            const string op = j.at("op").text("op");
            if (op == "rozmyj") {
                ink.farFrom = real(j.at("param"), "od");
                ink.farBlur = real(j.at("param"), "sigma");
            } else if (op == "przygas.f") {
                const Json& p = j.at("param");
                InkWash w;
                w.kind = InkWash::Dim;
                w.color = color(p.at("barwa"), "barwa");
                w.amount = real(p, "ile");
                w.blur = real(p, "rozm");
                const auto& c = list(p.at("srodek"), "srodek", 2);
                w.x = float(number(c[0], "srodek"));
                w.y = float(number(c[1], "srodek"));
                ink.washes.push_back(w);
            } else if (op == "plama_za" && o.drawn) {
                const Json& p = j.at("param");
                InkWash w;
                w.kind = InkWash::Spot;
                w.beyond = vec(p.at("P"), "P");
                w.blur = real(p, "r");
                w.amount = real(p, "ile");
                w.color = color(p.at("barwa"), "barwa");
                ink.washes.push_back(w);
            } else if ((op == "cienie" || op == "rzutnik") && o.drawn && known(j)) {
                InkWash w;
                w.kind = InkWash::Cast;
                w.cast = castOf(j.at("param"));
                w.color = w.cast->light;
                w.end = w.cast->dark;
                ink.washes.push_back(w);
            } else if (op == "oswietl" && o.drawn && known(j)) {
                const Json& p = j.at("param");
                InkWash w;
                w.kind = InkWash::Lamp;
                w.beyond = vec(p.at("P"), "P");
                w.blur = real(p, "r");
                w.color = vec(p.at("jasno"), "jasno");
                w.end = vec(p.at("ciemno"), "ciemno");
                ink.washes.push_back(w);
            } else if (op == "pas" && o.drawn) {
                const Json& p = j.at("param");
                InkWash w;
                w.kind = InkWash::Band;
                w.early = true;
                w.beyond = unit(vec(p.at("n"), "n"));
                w.from = dot(w.beyond, vec(p.at("P"), "P"));
                w.color = vec(p.at("jasno"), "jasno");
                w.end = vec(p.at("ciemno"), "ciemno");
                w.blur = std::max(1e-4f, real(p, "miek"));
                w.amount = real(p, "ramie");
                for (size_t i = 0; i < 6; ++i)
                    w.box[i] = float(number(list(p.at("gdzie"), "gdzie", 6)[i], "gdzie"));
                ink.washes.push_back(w);
            } else if (op == "rozjasnij" && o.drawn) {
                const Json& p = j.at("param");
                const string shape = p.at("ksztalt").text("ksztalt");
                InkWash w;
                w.kind = InkWash::Pool;
                w.from = shape == "krag" ? 0.f : shape == "drzwi" ? 1.f : 2.f;
                if (w.from == 2 && shape != "dal")
                    throw runtime_error("Unknown shape of light: " + shape);
                w.color = vec(p.at("jasno"), "jasno");
                w.end = vec(p.at("ciemno"), "ciemno");
                w.beyond = vec(p.at("dodaj"), "dodaj");
                for (size_t i = 0; i < 6; ++i)
                    w.box[i] = float(number(list(p.at("gdzie"), "gdzie", 6)[i], "gdzie"));
                ink.washes.push_back(w);
            } else if (op == "bryly" && o.drawn) {
                bodiesOf(j.at("param"), ink);
            } else if (op == "swiatla" && o.drawn) {
                lightOf(j.at("param"), ink.room);
            } else if (op == "swieci_karty" && o.drawn) {
                ink.room.shineFrom = real(j.at("param"), "prog");
                ink.room.shineAbove = real(j.at("param"), "z0");
            } else if (op == "niebo" && o.drawn) {
                ink.sky = std::make_shared<Picture>(inside(j.at("param").at("obraz").text("obraz")));
            } else if (op == "blask" && o.drawn) {
                ink.glow = real(j.at("param"), "ile");
            } else if (op == "odbicie" && o.drawn) {
                mirrorOf(k, j.at("param"), ink);
            } else if (op == "lampa" && o.drawn) {
                const Json& p = j.at("param");
                ink.halos.push_back(
                    {vec(p.at("P"), "P"), vec(p.at("barwa"), "barwa"), real(p, "r"), real(p, "ile"), true});
            } else if (op == "snop_w" && o.drawn) {
                const Json& p = j.at("param");
                InkWash w;
                w.kind = InkWash::Beam;
                w.beyond = vec(p.at("A"), "A");
                w.end = vec(p.at("B"), "B");
                w.color = vec(p.at("barwa"), "barwa");
                w.amount = real(p, "ile");
                w.x = float(number(list(p.at("r"), "r", 2)[0], "r"));
                w.y = float(number(list(p.at("r"), "r", 2)[1], "r"));
                ink.washes.push_back(w);
            } else if (op == "nakladka" && o.drawn) { // what somebody painted over the finished frame
                InkLayer l;
                const Json& p = j.at("param");
                auto s = std::make_shared<InkSheet>();
                const auto& size = list(p.at("rozmiar"), "rozmiar", 2);
                s->width = size[0].integer("rozmiar", 1, 16384);
                s->height = size[1].integer("rozmiar", 1, 16384);
                const auto at = shot.get<std::uint16_t>(p.at("gdzie").text("gdzie"), {-1, 2});
                // Eight numbers to a pixel: what is added, and what is left of the frame below. A plain
                // picture with its cover has four.
                constexpr size_t side = size_t(InkSheet::side) * InkSheet::side * 4;
                const auto tiles = shot.get<u8>(p.at("kafle").text("kafle"), {int(at.count / 2), -1});
                const bool plain = tiles.shape[1] == side;
                if (!plain && tiles.shape[1] != 2 * side)
                    throw runtime_error("A sheet over a drawing has an unexpected shape");
                s->at.resize(at.count / 2);
                std::memcpy(s->at.data(), at.data, at.count * sizeof(std::uint16_t));
                if (plain) {
                    s->rgba.resize(2 * tiles.count);
                    for (size_t i = 0; i < tiles.count; ++i) {
                        const size_t to = i / side * 2 * side + i % side;
                        s->rgba[to] = tiles.data[i];
                        s->rgba[to + side] = u8(255 - tiles.data[i | 3]);
                    }
                } else
                    s->rgba.assign(tiles.data, tiles.data + tiles.count);
                l.front = real(p, "tyl", 0) <= 0;
                l.sheet = s;
                ink.layers.push_back(l);
            } else if (op == "szyba" && o.drawn) {
                InkLayer l;
                l.glass = glassOf(j.at("param"));
                ink.layers.push_back(l);
            } else if (isSheet(j) && o.drawn) {
                const string name = j.at("param").at("obraz").text("obraz");
                InkLayer l;
                l.picture = std::make_shared<Picture>(inside(name));
                ink.layers.push_back(l);
            } else if (op == "przycisz_czerwien.f") {
                InkWash w;
                w.kind = InkWash::Calm;
                w.color = V{43, 15, 36} / 255;
                w.amount = real(j.at("param"), "ile");
                w.beyond = {0, 1, 0};
                w.from = real(j.at("param"), "od_y");
                ink.washes.push_back(w);
            }
        }
    }
};
void aim(Stage& s, const Camera& c, float aspect, float focus, float aperture) {
    s.rows[0] = {c.eye, 18 / aspect / c.tangent};
    s.rows[1] = {c.right, focus};
    s.rows[2] = {c.up, aperture};
    s.rows[3] = {c.ahead, 0};
}
V linear(V c) {
    auto f = [](float a) { return std::pow(std::clamp(a, 0.f, 1.f), 2.2f); };
    return {f(c.x), f(c.y), f(c.z)};
}

// The same scene for the traced paths. Paint becomes material, the light of the drawing becomes lamps, and
// the cards of the set shine with their own colours, so the picture keeps the palette of the film.
class Traced {
    std::shared_ptr<Record> record;
    RecordOptions o;
    World& world;
    std::map<const Picture*, int> faces; // material of a face
    std::map<int, int> bareSkin;         // material of a table of paint to the one of the skin in it
    std::set<int> dressed;
    static constexpr float brightest = 4;

    static int bankOf(int side) {
        int b = 0;
        while ((128 << b) < side && b < 5)
            ++b;
        return b;
    }
    // Share of one of the four texels around a place.
    static float corner(float x, float y, int k) { return (k & 1 ? x : 1 - x) * (k >> 1 ? y : 1 - y); }
    float store(int side, std::vector<u8> texels) {
        const int b = bankOf(side);
        auto& bank = world.textures[size_t(b)];
        bank.push_back(std::move(texels));
        return float(b << 12 | int(bank.size() - 1));
    }
    // Any function of a place in 0..1 as a square texture.
    template <class F> float bake(int side, F color) {
        side = 128 << bankOf(side);
        std::vector<u8> t(size_t(side) * size_t(side) * 4);
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const Row c = color((float(x) + .5f) / float(side), (float(y) + .5f) / float(side));
                u8* p = &t[4 * (size_t(y) * size_t(side) + size_t(x))];
                for (int i = 0; i < 3; ++i)
                    p[i] = u8(std::clamp(c.xyz[i], 0.f, 1.f) * 255 + .5f);
                p[3] = u8(std::clamp(c.w, 0.f, 1.f) * 255 + .5f);
            }
        return store(side, std::move(t));
    }
    // Light that the film curve turns back into this display colour, over `brightest` and as a texel.
    static V glow(V c, float gain) {
        auto f = [gain](float a) {
            const double y = std::min(.93, std::pow(double(std::clamp(a, 0.f, 1.f)), 2.2) * double(gain));
            // (2.51 x + .03) x / ((2.43 x + .59) x + .14) = y
            const double A = 2.51 - 2.43 * y, B = .03 - .59 * y, C = -.14 * y;
            const double x = (-B + std::sqrt(B * B - 4 * A * C)) / (2 * A) / .76;
            return float(std::pow(std::clamp(x / brightest, 0., 1.), 1 / 2.2));
        };
        return {f(c.x), f(c.y), f(c.z)};
    }
    V paint(const Record::Thing& t, int f) const {
        if (t.actor) {
            const Json& colours = t.actor->file.info.at("barwy");
            string name = t.actor->names[size_t(f)];
            if (name == "szyja")
                name = "skora";
            // One colour, or the three it takes in light, in shade and in deep shade.
            if (colours.has(name) && colours.at(name).type == Json::List)
                return color(list(colours.at(name), "barwy", 3)[0], "barwy");
            if (colours.has(name))
                return color(colours.at(name), "barwy");
        }
        return t.tones[size_t(f)][0];
    }
    Material material(const Record::Thing& t, int f) const {
        static const std::set<string> skin{"skora",   "zarost", "usta",  "policzek",
                                           "powieka", "szyja",  "piegi", "poblask"},
            metal{"zloto", "guzik", "zelazo"},
            polished{"pazury", "buty", "podeszwa", "daszek", "pasek", "zeby"},
            wet{"bialko", "teczowka", "teczowka2", "zrenica", "blik", "jezyk", "lza"};
        Material m;
        const V c = linear(paint(t, f));
        m.base = {c, 0};
        m.glow = {{}, .62f};
        const string name = t.actor ? t.actor->names[size_t(f)] : "";
        if (t.shines[size_t(f)]) {
            const V light = c * 3.2f;
            m.glow = {light, .3f};
        } else if (skin.count(name)) {
            m.kind = 4;
            m.glow.w = .5f;
        } else if (name == "wlosy" || name == "brwi") {
            m.kind = 11;
            m.glow.w = .42f;
        } else if (metal.count(name)) {
            m.base.w = .85f;
            m.glow.w = .34f;
        } else if (polished.count(name))
            m.glow.w = .36f;
        else if (wet.count(name))
            m.glow.w = .14f;
        else if (t.actor)
            m.kind = 10;
        return m;
    }
    void dress(const Record::Thing& now) {
        if (!dressed.insert(now.base).second)
            return;
        const Record::Thing t = record->firstOf(now);
        for (int f = 0; f < fieldsPerFigure; ++f)
            world.materials[size_t(t.base + f)] = material(t, f);
        if (!t.actor)
            return;
        for (size_t l = 0; l < t.actor->layers.size(); ++l) {
            const Picture& p = *t.actor->layers[l];
            Material& m = world.materials[size_t(t.base) + fieldsPerFigure + l];
            std::array<size_t, 64> count{};
            for (size_t i = 0; i < p.rgba.size(); i += 4 * 101)
                ++count[p.rgba[i] - 1];
            count[0] = 0;
            m = material(t, int(std::max_element(count.begin(), count.end()) - count.begin()));
            m.base = {{1, 1, 1}, 0};
            m.maps[0] = names(p, t, std::max(p.width, p.height), false);
            // Skin next to cloth in the same table: the same paint, but it takes light like skin.
            if (const int skin = t.actor->field("skora"); skin >= 0 && count[size_t(skin)]) {
                Material bare = material(t, skin);
                bare.base = m.base;
                bare.maps = m.maps;
                world.materials.push_back(bare);
                bareSkin[t.base + fieldsPerFigure + int(l)] = int(world.materials.size()) - 1;
            }
        }
    }
    // A picture of field names as a picture of paint, or of the light the shining fields give.
    float names(const Picture& p, const Record::Thing& t, int side, bool shining) {
        std::array<V, 65> paints{};
        for (int f = 0; f < 64; ++f)
            paints[size_t(f + 1)] = shining ? (t.shines[size_t(f)] ? paint(t, f) : V{}) : paint(t, f);
        paints[0] = shining ? V{} : paint(t, std::max(0, t.actor->field("skora")));
        const V stroke = times(paints[0], {.42f, .3f, .32f});
        return bake(side, [&](float u, float v) {
            const float x = u * float(p.width) - .5f, y = v * float(p.height) - .5f;
            const int i = int(std::floor(x)), j = int(std::floor(y));
            Row sum;
            for (int k = 0; k < 4; ++k) {
                const int a = std::clamp(i + (k & 1), 0, p.width - 1),
                          b = std::clamp(j + (k >> 1), 0, p.height - 1);
                const float w = corner(x - float(i), y - float(j), k);
                const u8* c = &p.rgba[4 * (size_t(b) * size_t(p.width) + size_t(a))];
                V paintOf = paints[std::min<size_t>(c[0] & 127, 64)];
                if (!shining)
                    paintOf = blend(paintOf, stroke, .85f * float(c[2]) / 255);
                sum.xyz = sum.xyz + paintOf * w;
            }
            sum.w = 1;
            return sum;
        });
    }
    void quad(V at, V right, V up, float half, int material) {
        const u32 base = u32(world.fixed.vertices.size());
        const V n = unit(cross(right, up));
        for (const auto& [x, y] : {std::pair{-1.f, -1.f}, {1.f, -1.f}, {1.f, 1.f}, {-1.f, 1.f}})
            world.fixed.vertices.push_back(
                {at + right * (x * half) + up * (y * half), n, .5f + .5f * x, .5f - .5f * y});
        world.fixed.faces.push_back({base, base + 1, base + 2, u32(material)});
        world.fixed.faces.push_back({base, base + 2, base + 3, u32(material)});
    }
    int shiny(float texture, bool solid, float gain = 1) {
        Material m;
        m.base = {{}, 0};
        m.glow = {{}, 1};
        m.maps = {solid ? texture : -1.f, -1, -1, texture};
        m.kind = solid ? 1.f : 9.f;
        m.cutoff = solid ? .5f : 0;
        m.lightScale = brightest * gain;
        world.materials.push_back(m);
        return int(world.materials.size()) - 1;
    }
    void card(const InkCard& c, int index, V eye, const InkPose& ink) {
        const Picture& p = *c.picture;
        const float w = c.box[1] - c.box[0], h = c.box[3] - c.box[2], tall = c.extent[3] - c.extent[2],
                    wide = c.extent[1] - c.extent[0];
        if (w <= 0 || h <= 0 || wide <= 0 || tall <= 0)
            return;
        const int side = std::min(2048, int(std::max(float(p.width) * w / wide, float(p.height) * h / tall)));
        const V n = unit(cross(c.right, c.up)), toEye = dot(n, eye - c.at) > 0 ? n : -n;
        auto sample = [&](float u, float v) { // premultiplied, u and v over the box
            const float x = (c.box[0] + u * w - c.extent[0]) / wide * float(p.width) - .5f,
                        y = (c.extent[3] - c.box[3] + v * h) / tall * float(p.height) - .5f;
            const int i = int(std::floor(x)), j = int(std::floor(y));
            Row sum;
            for (int k = 0; k < 4; ++k) {
                const int a = i + (k & 1), b = j + (k >> 1);
                if (a < 0 || b < 0 || a >= p.width || b >= p.height)
                    continue;
                const float q = corner(x - float(i), y - float(j), k) / 255;
                const u8* t = &p.rgba[4 * (size_t(b) * size_t(p.width) + size_t(a))];
                sum.xyz = sum.xyz + V{float(t[0]), float(t[1]), float(t[2])} * q;
                sum.w += float(t[3]) * q;
            }
            return sum;
        };
        float most = 0;
        for (size_t i = 3; i < p.rgba.size(); i += 4 * 13)
            most = std::max(most, float(p.rgba[i]) / 255 * c.cover);
        const bool solid = most > .5f;
        float gain = 1;
        V calm{};
        float red = 0;
        for (const auto& q : ink.washes)
            if (q.kind == InkWash::Dim)
                gain *= 1 - q.amount * (1 - (q.color.x + q.color.y + q.color.z) / 3);
            else if (dot(c.at, q.beyond) > q.from) {
                red = q.amount;
                calm = q.color;
            }
        const float away = std::abs(dot(c.at - eye, unit(cross(c.right, c.up)))),
                    fog = 1 - std::exp(-ink.mistDensity * std::max(0.f, away - ink.mistFrom));
        const float texture = bake(side, [&](float u, float v) {
            Row s = sample(u, v);
            V paintOf = times(solid && s.w > .004f ? s.xyz / s.w : s.xyz, c.tint);
            const float m = std::clamp((paintOf.x - 1.6f * paintOf.y) / .2f, 0.f, 1.f) * red;
            paintOf = blend(paintOf * (1 - m) + calm * (m * .42f), ink.mist * (solid ? 1.f : s.w), fog);
            return Row{glow(paintOf * (solid ? 1.f : c.cover), gain),
                       solid ? std::min(1.f, s.w * c.cover) : 1.f};
        });
        const int material = shiny(texture, solid);
        // Only the cells with paint in them. A ray that walks through a stack of empty cards would run out
        // of steps before it reaches the wall behind them.
        const int cells = 40, across = std::clamp(int(cells * std::min(1.f, w / h)), 2, cells),
                  down = std::clamp(int(cells * std::min(1.f, h / w)), 2, cells);
        // Cards of one plane keep their order by a hair.
        const V lift = toEye * (.0005f * float(index));
        for (int y = 0; y < down; ++y)
            for (int x = 0; x < across; ++x) {
                bool any = false;
                for (int k = 0; k < 49 && !any; ++k) {
                    const float u = (float(x) + float(k % 7) / 6) / float(across),
                                v = (float(y) + float(k / 7) / 6) / float(down);
                    any = sample(u, v).w * c.cover > (solid ? .3f : .01f);
                }
                if (!any)
                    continue;
                const u32 base = u32(world.fixed.vertices.size());
                for (const auto& [i, j] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
                    const float u = float(x + i) / float(across), v = float(y + j) / float(down);
                    const V p = c.at + c.right * (c.box[0] + u * w) + c.up * (c.box[3] - v * h);
                    world.fixed.vertices.push_back({p + lift, toEye, u, v});
                }
                world.fixed.faces.push_back({base, base + 1, base + 2, u32(material)});
                world.fixed.faces.push_back({base, base + 2, base + 3, u32(material)});
            }
    }
    void set() {
        InkPose ink;
        const V eye = record->paintStill(ink);
        int index = 0;
        for (const auto& c : ink.cards)
            card(c, index++, eye, ink);
        if (ink.moonRadius > 0) {
            const V way = unit(ink.moon - eye), right = unit(cross(way, {0, 0, 1})), up = cross(right, way);
            const float turn = std::cos(tau * ink.moonPhase);
            const V pale{.953f, .925f, .824f};
            auto disc = [&](float u, float v) {
                const float x = 2 * u - 1, y = 1 - 2 * v, e = turn * std::sqrt(std::max(0.f, 1 - y * y));
                const bool lit = x * x + y * y < 1 && (ink.moonPhase < .5f ? x > e : -x > e);
                return Row{glow(pale, .8f), lit ? 1.f : 0.f};
            };
            auto halo = [&](float u, float v) {
                const float r = 9 * std::sqrt(square_(u - .5f) + square_(v - .5f));
                const float fall = std::exp(-1.15f * std::pow(std::max(r - 1, 0.f), 1.1f));
                return Row{glow(pale * (.30f * fall * (1 - smooth(3.4f, 4.5f, r))), 1), 1};
            };
            const int face = shiny(bake(256, disc), true), air = shiny(bake(256, halo), false);
            quad(ink.moon, right, up, ink.moonRadius, face);
            quad(ink.moon - way * .05f, right, up, 4.5f * ink.moonRadius, air);
        }
    }

  public:
    Traced(std::shared_ptr<Record> r, const RecordOptions& options, World& w)
        : record(std::move(r)), o(options), world(w) {
        world.materials.resize(size_t(record->materials()));
        set();
        std::set<const Json*> seen;
        std::map<int, int> sides; // of the faces of one thing
        for (int k = o.start; k < o.start + o.frames; ++k)
            for (const auto& ob : record->cast(k)) {
                if (!seen.insert(&ob).second)
                    continue;
                const Record::Thing t = record->describe(ob);
                dress(t);
                if (!t.face || faces.count(t.face.get()))
                    continue;
                int& side = sides[t.base];
                if (!side)
                    for (side = 512; side < 2048 && float(side) < 1.5f * record->pixels(t);)
                        side *= 2;
                const Record::Thing first = record->firstOf(t);
                Material f = material(first, std::max(0, t.actor->field("skora")));
                f.base = {{1, 1, 1}, 0};
                f.maps[0] = names(*t.face, first, side, false);
                f.maps[3] = names(*t.face, first, side / 2, true);
                f.lightScale = 3.2f;
                world.materials.push_back(f);
                faces[t.face.get()] = int(world.materials.size()) - 1;
            }
        if (world.materials.size() > 8192)
            throw runtime_error("This shot has more things than Forge has materials");
    }
    void pose(Pose& pose, double seconds) {
        const int k = record->frame(seconds);
        auto m = record->moment(k);
        const Camera c = record->camera(k);
        if (c.shift[0] || c.shift[1])
            throw runtime_error("Only a drawing can have a shifted frame");
        Mesh& mesh = pose.moving;
        mesh = std::move(m.build.mesh);
        // The face comes from the picture of this moment, the rest from what is under it.
        std::vector<u32> copy(mesh.vertices.size(), ~0u);
        for (auto& f : mesh.faces) {
            const Record::Thing* t = nullptr;
            for (const auto& q : m.things)
                if (int(f.m) >= q.base && int(f.m) < q.base + block)
                    t = &q;
            if (const auto bare = bareSkin.find(int(f.m)); t && bare != bareSkin.end()) {
                const Picture& p = *t->actor->layers[size_t(bare->first - t->base - fieldsPerFigure)];
                const Vertex &a = mesh.vertices[f.a], &b = mesh.vertices[f.b], &d = mesh.vertices[f.c];
                if (paintAt(p, (a.u + b.u + d.u) / 3, (a.v + b.v + d.v) / 3) == t->actor->field("skora"))
                    f.m = u32(bare->second);
            }
            const u32 over[3] = {m.build.marks[f.a].over, m.build.marks[f.b].over, m.build.marks[f.c].over};
            if (!t || !t->face || !over[0] || !over[1] || !over[2])
                continue;
            const auto found = faces.find(t->face.get());
            if (found == faces.end())
                throw runtime_error("Ask for the frames of a record before they are drawn");
            float u = 0, v = 0;
            for (u32 q : over) {
                u += float(q & 65535) / 65535 / 3;
                v += float(q >> 16) / 65535 / 3;
            }
            const Picture& p = *t->face;
            const size_t x = std::min(size_t(u * float(p.width)), size_t(p.width - 1)),
                         y = std::min(size_t(v * float(p.height)), size_t(p.height - 1));
            if (!(p.rgba[4 * (y * size_t(p.width) + x)] & 127))
                continue;
            u32* id[3] = {&f.a, &f.b, &f.c};
            for (int i = 0; i < 3; ++i) {
                u32& to = copy[*id[i]];
                if (to == ~0u) {
                    Vertex q = mesh.vertices[*id[i]];
                    q.u = float(over[i] & 65535) / 65535;
                    q.v = float(over[i] >> 16) / 65535;
                    to = u32(mesh.vertices.size());
                    mesh.vertices.push_back(q);
                }
                *id[i] = to;
            }
            f.m = u32(found->second);
        }
        const InkPose& ink = *m.ink;
        const V subject = m.things.empty() ? c.eye + c.ahead * 3 : m.focus;
        const float focus = std::max(.2f, dot(subject - c.eye, c.ahead));
        // A disc of confusion two sigma wide at the horizon looks like the blur of the painted distance.
        const float focal = 540 / c.tangent,
                    aperture = ink.farBlur > 0 ? 2 * ink.farBlur * focus / focal : .0004f * focus;
        Stage& s = pose.stage;
        aim(s, c, o.aspect, focus, aperture);
        const InkLamp& lamp = ink.lamps[m.things.empty() ? 0 : size_t(m.things[0].lamp)];
        const V shade = linear(m.shade), deep = linear(m.deep), light = linear(m.light);
        s.environment(linear(ink.zenith) * .6f, linear(ink.horizon) * .8f, linear(ink.mist), 0, 1, .10f,
                      shade * .30f, deep * .16f);
        s.rows[8] = {{float(seconds), 1, 0}, 0};
        const float near = std::min(1.5f, focus * .6f);
        s.softbox(subject + lamp.key * near, subject, light, 4.4f * near * near, .5f, .5f);
        if (lamp.rimWidth > 0)
            s.softbox(subject + lamp.rim * near, subject, linear(lamp.rimColor), 7.f * near * near, .45f,
                      .9f);
        // A weak light from the side of the camera, in the colour of the shade: a glint in the eyes.
        s.softbox(c.eye + c.up * .35f + c.right * .2f, subject, shade, .55f * focus * focus, .4f, .4f);
        int count = 0;
        for (const auto& l : ink.halos)
            if (length(l.at - subject) < 9 && count++ < 6)
                s.light(l.at, linear(l.color), 5 * l.strength * l.radius, .08f);
    }
};
} // namespace

std::vector<float> clouds(unsigned seed, double largest, double wide) {
    // Five lattices of random numbers, each one finer and weaker, laid over the sheet as cubic curves.
    constexpr int side = 512;
    Numbers draw(seed);
    std::vector<double> sum(size_t(side) * side);
    double all = 0;
    for (int octave = 0; octave < 5; ++octave) {
        const double patch = largest / (1 << octave), weight = std::pow(.55, octave);
        const int rows = std::max(2, int(side / patch)) + 3,
                  columns = std::max(2, int(side / patch / wide)) + 3;
        std::vector<double> knots(size_t(rows) * size_t(columns));
        for (auto& v : knots)
            v = draw();
        auto curve = [](int i, int n, int* at, double* share) {
            const double x = (i + .5) * n / side - .5, f = x - std::floor(x), a = -.75;
            share[0] = ((a * (f + 1) - 5 * a) * (f + 1) + 8 * a) * (f + 1) - 4 * a;
            share[1] = ((a + 2) * f - (a + 3)) * f * f + 1;
            share[2] = ((a + 2) * (1 - f) - (a + 3)) * (1 - f) * (1 - f) + 1;
            share[3] = 1 - share[0] - share[1] - share[2];
            for (int j = 0; j < 4; ++j)
                at[j] = std::clamp(int(std::floor(x)) - 1 + j, 0, n - 1);
        };
        std::vector<double> line(size_t(rows) * side);
        int at[4];
        double share[4];
        for (int x = 0; x < side; ++x) {
            curve(x, columns, at, share);
            for (int y = 0; y < rows; ++y)
                for (int j = 0; j < 4; ++j)
                    line[size_t(y) * side + size_t(x)] +=
                        share[j] * knots[size_t(y) * size_t(columns) + size_t(at[j])];
        }
        for (int y = 0; y < side; ++y) {
            curve(y, rows, at, share);
            for (int x = 0; x < side; ++x)
                for (int j = 0; j < 4; ++j)
                    sum[size_t(y) * side + size_t(x)] +=
                        weight * share[j] * line[size_t(at[j]) * side + size_t(x)];
        }
        all += weight;
    }
    std::vector<float> out;
    for (double v : sum)
        out.push_back(float(std::clamp((v / all - .5) * 1.9 + .5, 0., 1.)));
    return out;
}
std::vector<float> pressure(unsigned seed, size_t count) {
    Numbers uniform(seed);
    std::vector<float> out;
    while (out.size() < count) {
        double a, b, r;
        do {
            a = 2 * uniform() - 1;
            b = 2 * uniform() - 1;
            r = a * a + b * b;
        } while (r >= 1 || r == 0);
        const double f = std::sqrt(-2 * std::log(r) / r);
        out.insert(out.end(), {float(f * b), float(f * a)});
    }
    out.resize(count);
    return out;
}
std::vector<float> paper(int width, int height) {
    const int w = width + 256, h = height + 256, w2 = w / 2 + 1, h2 = h / 2 + 1;
    const size_t fine = size_t(w) * size_t(h);
    const auto numbers = pressure(5, fine + size_t(w2) * size_t(h2));
    // A blur of half a pixel. Behind the edge the sheet is mirrored.
    float bell[3] = {1, std::exp(-2.f), std::exp(-8.f)};
    const float sum = bell[0] + 2 * (bell[1] + bell[2]);
    for (float& b : bell)
        b /= sum;
    std::vector<float> rows(fine), out(fine);
    const auto blur = [&](const float* from, float* to, int n, int step) {
        for (int i = 0; i < n; ++i) {
            float v = bell[0] * from[i * step];
            for (int k = 1; k < 3; ++k) {
                const int below = std::abs(i - k), above = i + k < n ? i + k : 2 * (n - 1) - i - k;
                v += bell[k] * (from[below * step] + from[above * step]);
            }
            to[i * step] = v;
        }
    };
    for (int y = 0; y < h; ++y)
        blur(&numbers[size_t(y) * size_t(w)], &rows[size_t(y) * size_t(w)], w, 1);
    for (int x = 0; x < w; ++x)
        blur(&rows[size_t(x)], &out[size_t(x)], h, w);
    // Coarser flakes of twice the size lie under it.
    const auto place = [](int i, int large, int small) {
        const float at =
            std::clamp((float(i) + .5f) * float(small) / float(large) - .5f, 0.f, float(small - 1));
        const int low = std::min(int(at), small - 2);
        return std::pair{low, at - float(low)};
    };
    for (int y = 0; y < h; ++y) {
        const auto [v, fy] = place(y, h, h2);
        const float *top = &numbers[fine + size_t(v) * size_t(w2)], *below = top + w2;
        for (int x = 0; x < w; ++x) {
            const auto [u, fx] = place(x, w, w2);
            const float flake = (top[u] * (1 - fx) + top[u + 1] * fx) * (1 - fy) +
                                (below[u] * (1 - fx) + below[u + 1] * fx) * fy;
            float& o = out[size_t(y) * size_t(w) + size_t(x)];
            o = 1.15f * o + .22f * flake;
        }
    }
    return out;
}
std::array<int, 2> paperShift(int frame) {
    std::mt19937 bits(unsigned(frame) * 7 + 1);
    const int y = int(bits() & 255), x = int(bits() & 255);
    return {x, y};
}
namespace {
// A film that arrives in pieces. One thread reads them, a few prepare their frames, and whoever draws takes
// the frames in the order in which they came. The queue is short, so the writer waits with the drawing.
class Reel {
    struct Piece {
        Blob blob;
        std::vector<std::unique_ptr<Pose>> frames;
        size_t taken = 0;
        bool started = false;
        std::exception_ptr failure;
    };
    std::istream& in;
    fs::path home;
    RecordOptions o;
    std::shared_ptr<Gallery> gallery = std::make_shared<Gallery>();
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::shared_ptr<Piece>> queue;
    bool ended = false, stop = false;
    std::exception_ptr failure;
    std::vector<std::thread> threads;
    size_t depth, ahead, ready = 0; // pieces in the queue, frames that may wait, frames that do

    void read() {
        try {
            for (;;) {
                auto p = std::make_shared<Piece>();
                if (!Blob::next(in, p->blob))
                    break;
                if (p->blob.info.has("aktor")) {
                    const string name = p->blob.info.at("aktor").text("aktor");
                    auto a = std::make_shared<Actor>(std::move(p->blob));
                    std::lock_guard<std::mutex> lock(gallery->mu);
                    gallery->actors[name] = std::move(a);
                    continue;
                }
                if (p->blob.info.has("bryly")) // the bodies of a set come once for the whole film
                    for (const auto& n : list(p->blob.info.at("bryly"), "bryly")) {
                        const string name = n.text("bryly");
                        std::lock_guard<std::mutex> lock(gallery->mu);
                        auto& s = gallery->shapes[name];
                        if (!s)
                            s = Record::shapeFrom(p->blob, name);
                    }
                if (p->blob.info.has("mapy")) // and so do the maps of its floors
                    for (const auto& j : list(p->blob.info.at("mapy"), "mapy")) {
                        std::lock_guard<std::mutex> lock(gallery->mu);
                        auto& s = gallery->grounds[list(j, "mapy", 4)[0].text("mapy")];
                        if (!s)
                            s = Record::groundFrom(p->blob, j);
                    }
                p->frames.resize(list(p->blob.info.at("tory").at(o.track).at("chwila"), "chwila", 1).size());
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [&] { return stop || queue.size() < depth; });
                if (stop)
                    return;
                queue.push_back(std::move(p));
                cv.notify_all();
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(mu);
            failure = std::current_exception();
        }
        std::lock_guard<std::mutex> lock(mu);
        ended = true;
        cv.notify_all();
    }
    void work() {
        for (;;) {
            std::shared_ptr<Piece> p;
            {
                std::unique_lock<std::mutex> lock(mu);
                auto idle = [&] {
                    return std::find_if(queue.begin(), queue.end(),
                                        [](const auto& q) { return !q->started; });
                };
                cv.wait(lock, [&] { return stop || idle() != queue.end() || ended; });
                const auto i = idle();
                if (stop || i == queue.end())
                    return;
                p = *i;
                p->started = true;
            }
            try {
                Record record(std::move(p->blob), home, o, gallery);
                for (size_t k = 0; k < p->frames.size(); ++k) {
                    {
                        // Frames of later pieces wait for their turn, or a fast recorder would fill the
                        // memory. The frame that is wanted next never does.
                        std::unique_lock<std::mutex> lock(mu);
                        cv.wait(lock,
                                [&] { return stop || ready < ahead || (queue[0] == p && k == p->taken); });
                        if (stop)
                            return;
                        ++ready;
                    }
                    auto pose = std::make_unique<Pose>();
                    drawn(record, int(k), o.aspect, *pose);
                    std::lock_guard<std::mutex> lock(mu);
                    p->frames[k] = std::move(pose);
                    cv.notify_all();
                }
            } catch (...) {
                std::lock_guard<std::mutex> lock(mu);
                p->failure = std::current_exception();
                cv.notify_all();
            }
        }
    }

  public:
    static void drawn(Record& record, int k, float aspect, Pose& pose) {
        auto m = record.moment(k);
        const Camera c = record.camera(k);
        aim(pose.stage, c, aspect, std::max(.2f, dot(m.focus - c.eye, c.ahead)), 0);
        pose.stage.rows[8] = {{float(k) / 24, 1, 0}, 0};
        pose.moving = std::move(m.build.mesh);
        std::vector<InkLayer> layers;
        for (const auto& s : record.soft(k)) {
            auto part = record.moment(k, &s);
            auto drawing = std::make_shared<Pose>();
            drawing->stage = pose.stage;
            drawing->moving = std::move(part.build.mesh);
            drawing->ink = part.ink;
            InkLayer l;
            l.pose = drawing;
            l.blur = s.first;
            l.front = s.second;
            layers.push_back(l);
        }
        m.ink->layers.insert(m.ink->layers.begin(), layers.begin(), layers.end());
        layers.clear();
        for (const auto& q : record.mirrors(k)) {
            const Record::Through other(record, q.track);
            auto seen = record.moment(q.frame);
            const Camera from = record.camera(q.frame);
            auto drawing = std::make_shared<Pose>();
            aim(drawing->stage, from, aspect, std::max(.2f, dot(seen.focus - from.eye, from.ahead)), 0);
            drawing->stage.rows[8] = pose.stage.rows[8];
            drawing->moving = std::move(seen.build.mesh);
            drawing->ink = seen.ink;
            InkLayer l;
            l.pose = drawing;
            l.mirror = q.glass;
            l.front = false;
            layers.push_back(l);
        }
        m.ink->layers.insert(m.ink->layers.begin(), layers.begin(), layers.end());
        pose.ink = m.ink;
    }
    Reel(std::istream& from, const fs::path& at, const RecordOptions& options)
        : in(from), home(fs::absolute(at)), o(options) {
        const size_t workers = o.lean ? 1 : std::clamp<size_t>(std::thread::hardware_concurrency() / 4, 1, 4);
        depth = workers + 1;
        ahead = 2 * workers + 1;
        threads.emplace_back(&Reel::read, this);
        for (size_t i = 0; i < workers; ++i)
            threads.emplace_back(&Reel::work, this);
    }
    ~Reel() {
        {
            std::lock_guard<std::mutex> lock(mu);
            stop = true;
        }
        cv.notify_all();
        // A reader that still waits for its writer cannot be woken. The process ends without it.
        if (ended)
            threads[0].join();
        else
            threads[0].detach();
        for (size_t i = 1; i < threads.size(); ++i)
            threads[i].join();
    }
    void next(Pose& pose) {
        std::unique_lock<std::mutex> lock(mu);
        cv.wait(lock, [&] {
            return queue.empty() ? ended : queue[0]->failure || queue[0]->frames[queue[0]->taken];
        });
        if (queue.empty()) {
            if (failure)
                std::rethrow_exception(failure);
            throw runtime_error("The stream of records has fewer frames than --frames asks for");
        }
        const auto p = queue[0];
        if (!p->frames[p->taken])
            std::rethrow_exception(p->failure);
        pose = std::move(*p->frames[p->taken]);
        p->frames[p->taken].reset();
        --ready;
        if (++p->taken == p->frames.size())
            queue.pop_front();
        cv.notify_all();
    }
};
} // namespace
void listUnknown(std::istream& in, const fs::path& home, const RecordOptions& options, std::ostream& out) {
    RecordOptions o = options;
    auto film = std::make_shared<Gallery>();
    Blob b;
    for (int piece = 0; Blob::next(in, b);) {
        if (b.info.has("aktor")) {
            const string name = b.info.at("aktor").text("aktor");
            film->actors[name] = std::make_shared<Actor>(std::move(b));
            continue;
        }
        std::set<string> names;
        o.unknown = &names;
        try {
            Record(std::move(b), home, o, film);
        } catch (const std::exception& e) {
            names.insert(e.what());
        }
        for (const auto& n : names)
            out << piece << '\t' << n << '\n';
        ++piece;
    }
    out.flush();
}
World readRecords(std::istream& in, const fs::path& home, const RecordOptions& options) {
    if (!options.drawn)
        throw runtime_error("A stream of records needs --path ink");
    auto reel = std::make_shared<Reel>(in, home, options);
    World world;
    world.drawn = true;
    world.materials.resize(8192); // as many as a face can name, each frame brings the ones it has
    world.animate = [reel, options, seen = -1](Pose& pose, double seconds) mutable {
        const int k = int(std::lround(seconds * 24));
        if (k != ++seen)
            throw runtime_error("A stream of records can only be drawn from its first frame on");
        reel->next(pose);
    };
    return world;
}
World readRecord(const fs::path& shot, const RecordOptions& options) {
    auto record = std::make_shared<Record>(shot, options);
    World world;
    world.drawn = options.drawn;
    if (!options.drawn) {
        auto traced = std::make_shared<Traced>(record, options, world);
        world.animate = [traced](Pose& pose, double seconds) { traced->pose(pose, seconds); };
        return world;
    }
    world.materials.resize(size_t(record->materials()));
    world.animate = [record, options](Pose& pose, double seconds) {
        const int k = record->frame(seconds);
        Reel::drawn(*record, k, options.aspect, pose);
    };
    return world;
}
} // namespace forge
