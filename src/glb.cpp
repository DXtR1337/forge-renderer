// SPDX-License-Identifier: MIT
#include "glb.hpp"
#include "geometry.hpp"
#include "json.hpp"
#include <cstring>
#include <numeric>
#include <set>

namespace forge {
namespace {
using film::Json;
using std::runtime_error;
using std::string;
using Object = std::initializer_list<std::pair<string, Json>>;

Json obj(Object values) {
    Json o = Json::object();
    for (auto& pair : values)
        o[pair.first] = pair.second;
    return o;
}
Json list(std::initializer_list<Json> values) {
    Json a = Json::array();
    a.list = values;
    return a;
}
V yUp(V v) {
    return {v.x, v.z, -v.y};
}
Json xyz(V v) {
    return list({v.x, v.y, v.z});
}
V safeUnit(V v) {
    return square(v) > 1e-14f ? unit(v) : V{0, 0, 1};
}
float sat(float v) {
    return std::clamp(v, 0.f, 1.f);
}

using Quaternion = std::array<float, 4>;
Quaternion rotation(const Stage& stage) {
    V a = yUp(unit(stage.rows[1].xyz)), c = yUp(-unit(stage.rows[3].xyz));
    V b = unit(cross(c, a));
    a = unit(cross(b, c));
    if (dot(b, yUp(stage.rows[2].xyz)) < 0.f)
        throw runtime_error("GLB camera expects a right-handed view basis");
    // Largest component first to avoid division by a small number near a half turn.
    Quaternion d{1 + a.x - b.y - c.z, 1 - a.x + b.y - c.z, 1 - a.x - b.y + c.z, 1 + a.x + b.y + c.z};
    auto index = std::max_element(d.begin(), d.end()) - d.begin();
    Quaternion q{};
    if (index == 0)
        q = {d[0], b.x + a.y, c.x + a.z, b.z - c.y};
    if (index == 1)
        q = {b.x + a.y, d[1], c.y + b.z, c.x - a.z};
    if (index == 2)
        q = {c.x + a.z, c.y + b.z, d[2], a.y - b.x};
    if (index == 3)
        q = {b.z - c.y, c.x - a.z, a.y - b.x, d[3]};
    float norm = std::sqrt(std::inner_product(q.begin(), q.end(), q.begin(), 0.f));
    for (auto& x : q)
        x /= norm;
    return q;
}

struct BinaryScene {
    Json doc = obj({{"asset", obj({{"version", "2.0"}, {"generator", "Forge"}})}, {"scene", 0}});
    Json nodes = Json::array(), meshes = Json::array(), materials = Json::array(), views = Json::array(),
         access = Json::array();
    Json roots = Json::array(), channels = Json::array(), samplers = Json::array();
    std::vector<u8> bin;
    std::vector<size_t> order;
    int clock = -1;
    std::set<string> used;
    std::map<u32, int> slots;

    int node(Json item) {
        roots.list.emplace_back(int(nodes.list.size()));
        nodes.list.push_back(std::move(item));
        return int(nodes.list.size() - 1);
    }
    int view(const void* ptr, size_t n, int target = 0, int stride = 0) {
        if (!n || n % 4 || n + bin.size() > (512ull << 20))
            throw runtime_error("GLB exceeds 512 MiB");
        auto v = obj({{"buffer", 0}, {"byteOffset", int(bin.size())}, {"byteLength", int(n)}});
        if (target)
            v["target"] = target;
        if (stride)
            v["byteStride"] = stride;
        bin.insert(bin.end(), static_cast<const u8*>(ptr), static_cast<const u8*>(ptr) + n);
        views.list.push_back(std::move(v));
        return int(views.list.size() - 1);
    }
    int accessor(int buffer, int count, string type, int offset = 0, int component = 5126) {
        auto a =
            obj({{"bufferView", buffer}, {"count", count}, {"type", type}, {"componentType", component}});
        if (offset)
            a["byteOffset"] = offset;
        access.list.push_back(std::move(a));
        return int(access.list.size() - 1);
    }
    void animate(int dest, const string& path, int output) {
        channels.list.push_back(
            obj({{"sampler", int(samplers.list.size())}, {"target", obj({{"node", dest}, {"path", path}})}}));
        samplers.list.push_back(obj({{"input", clock}, {"output", output}, {"interpolation", "LINEAR"}}));
    }
    template <class T> void transforms(int dest, const string& path, const std::vector<T>& data) {
        if (data.size() < 2)
            return;
        bool still = true;
        for (auto& x : data)
            still &= std::memcmp(&x, &data[0], sizeof(T)) == 0;
        if (still)
            return;
        const int stream = view(data.data(), data.size() * sizeof(T));
        animate(dest, path, accessor(stream, int(data.size()), sizeof(T) == 12 ? "VEC3" : "VEC4"));
    }
    int material(const World& world, u32 word) {
        if (slots.count(word))
            return slots.at(word);
        if (slots.size() >= 8192)
            throw runtime_error("GLB exceeds 8192 material variants");
        const auto& m = world.materials.at(word & 8191u);
        for (auto x : m.maps)
            if (x >= 0)
                throw runtime_error("GLB export currently requires untextured materials");
        V c = m.base.xyz;
        u32 tint = word >> 13u;
        if (tint)
            for (int i = 0; i < 3; i++) {
                float mul = float((tint >> (6 * i)) & 63u) / 63.f;
                c[i] *= mul * mul;
            }
        bool glass = m.kind == 3 || m.kind == 7;
        auto pbr = obj({{"baseColorFactor", list({sat(c.x), sat(c.y), sat(c.z), glass ? .26 : 1.})},
                        {"metallicFactor", sat(m.base.w)},
                        {"roughnessFactor", sat(m.glow.w)}});
        V g = larger(m.glow.xyz, {});
        float k = std::max({1.f, g.x, g.y, g.z});
        auto item = obj({{"name", "Material " + std::to_string(word)},
                         {"pbrMetallicRoughness", pbr},
                         {"doubleSided", true},
                         {"emissiveFactor", xyz(g / k)},
                         {"extras", obj({{"forgeMaterial", int(word & 8191u)}, {"forgeKind", m.kind}})}});
        if (glass)
            item["alphaMode"] = "BLEND";
        if (k > 1) {
            used.insert("KHR_materials_emissive_strength");
            item["extensions"] = obj({{"KHR_materials_emissive_strength", obj({{"emissiveStrength", k}})}});
        }
        slots[word] = int(materials.list.size());
        materials.list.push_back(std::move(item));
        return slots.at(word);
    }
    void begin(const std::vector<double>& times) {
        order.resize(times.size());
        std::iota(order.begin(), order.end(), size_t(0));
        if (times.size() < 2)
            return;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return times[a] < times[b]; });
        std::vector<float> relative;
        for (auto i : order) {
            float v = float(times[i] - times[order.front()]);
            if (!relative.empty() && v <= relative.back())
                throw runtime_error("GLB animation requires increasing key times");
            relative.push_back(v);
        }
        clock = accessor(view(relative.data(), relative.size() * 4), int(relative.size()), "SCALAR");
        access.list.back()["min"] = list({0});
        access.list.back()["max"] = list({relative.back()});
    }
    void mesh(const World& world, const Mesh& m, const string& name,
              const std::vector<Pose>* motion = nullptr) {
        if (m.faces.empty())
            return;
        validateMesh(m, world.materials.size());
        std::vector<Vertex> verts = m.vertices;
        Bounds bb;
        for (auto& v : verts) {
            v.p = yUp(v.p);
            bb.add(v.p);
            v.n = yUp(safeUnit(v.n));
        }
        int stream = view(verts.data(), verts.size() * sizeof(Vertex), 34962, 32);
        int nv = int(verts.size());
        int positions = accessor(stream, nv, "VEC3");
        access.list.back()["min"] = xyz(bb.lo);
        access.list.back()["max"] = xyz(bb.hi);
        int normals = accessor(stream, nv, "VEC3", 12);
        int tex = accessor(stream, nv, "VEC2", 24);
        auto attributes = obj({{"POSITION", positions}, {"NORMAL", normals}, {"TEXCOORD_0", tex}});
        auto targets = Json::array();
        if (motion && motion->size() > 1) {
            std::vector<V> dp(nv), dn(nv);
            for (size_t j = 1; j < motion->size(); ++j) {
                const auto& next = motion->at(j).moving;
                Bounds delta;
                for (int k = 0; k < nv; ++k) {
                    const auto& v = next.vertices[k];
                    dp[k] = yUp(v.p) - verts[k].p;
                    dn[k] = yUp(safeUnit(v.n)) - verts[k].n;
                    delta.add(dp[k]);
                    if (v.u != verts[k].u || v.v != verts[k].v)
                        throw runtime_error("Animated GLB requires constant UV coordinates");
                }
                int pos = accessor(view(dp.data(), nv * sizeof(V), 34962), nv, "VEC3");
                access.list.back()["min"] = xyz(delta.lo);
                access.list.back()["max"] = xyz(delta.hi);
                int normal = accessor(view(dn.data(), nv * sizeof(V), 34962), nv, "VEC3");
                targets.list.push_back(obj({{"POSITION", pos}, {"NORMAL", normal}}));
            }
        }
        std::map<u32, std::vector<u32>> groups;
        for (auto& f : m.faces) {
            if (groups.size() >= 8192 && !groups.count(f.m))
                throw runtime_error("Too many GLB primitives");
            auto& indices = groups[f.m];
            indices.insert(indices.end(), {f.a, f.b, f.c});
        }
        if (groups.size() * targets.list.size() > 32768)
            throw runtime_error("Too many GLB morph channels");
        Json primitives = Json::array();
        for (auto& group : groups) {
            auto& indices = group.second;
            int viewIndex = view(indices.data(), indices.size() * 4, 34963);
            int face = accessor(viewIndex, int(indices.size()), "SCALAR", 0, 5125);
            auto primitive = obj(
                {{"attributes", attributes}, {"indices", face}, {"material", material(world, group.first)}});
            if (!targets.list.empty())
                primitive["targets"] = targets;
            primitives.list.push_back(std::move(primitive));
        }
        int dest = node(obj({{"name", name}, {"mesh", int(meshes.list.size())}}));
        auto mesh = obj({{"name", name}, {"primitives", primitives}});
        if (!targets.list.empty()) {
            Json rest = Json::array();
            rest.list.assign(targets.list.size(), Json(0));
            mesh["weights"] = std::move(rest);
            std::vector<float> weights;
            for (auto i : order)
                for (size_t j = 1; j <= targets.list.size(); ++j)
                    weights.push_back(i == j ? 1.f : 0.f);
            animate(dest, "weights",
                    accessor(view(weights.data(), weights.size() * 4), int(weights.size()), "SCALAR"));
        }
        meshes.list.push_back(std::move(mesh));
    }
    void camera(const std::vector<Pose>& poses, const Options& options) {
        const auto& s = poses[0].stage;
        std::vector<Quaternion> rotations;
        std::vector<V> translations;
        auto extras = Json::object();
        extras["focalLengthMM"] = Json::array();
        extras["focusDistance"] = Json::array();
        for (auto i : order) {
            const Stage& shot = poses[i].stage;
            auto next = rotation(shot);
            if (!rotations.empty() &&
                std::inner_product(next.begin(), next.end(), rotations.back().begin(), 0.f) < 0)
                for (auto& c : next)
                    c = -c;
            rotations.push_back(next);
            translations.push_back(yUp(shot.rows[0].xyz));
            extras["focalLengthMM"].list.emplace_back(shot.rows[0].w);
            extras["focusDistance"].list.emplace_back(shot.rows[1].w);
        }
        auto q = rotation(s);
        double aspect = double(options.width) / options.height;
        double fov = 2 * std::atan(18. / (s.rows[0].w * aspect));
        auto params = obj({{"aspectRatio", aspect}, {"yfov", fov}, {"znear", .001}});
        doc["cameras"] = list({obj(
            {{"name", "Forge lens"}, {"type", "perspective"}, {"perspective", params}, {"extras", extras}})});
        int dest = node(obj({{"name", "Camera"},
                             {"camera", 0},
                             {"translation", xyz(yUp(s.rows[0].xyz))},
                             {"rotation", list({q[0], q[1], q[2], q[3]})}}));
        transforms(dest, "translation", translations);
        transforms(dest, "rotation", rotations);
    }
    void lights(const std::vector<Pose>& poses) {
        auto& r = poses[0].stage.rows;
        int n = int(r[8].xyz.z);
        if (!n)
            return;
        auto sources = Json::array();
        for (int j = 0; j < n; ++j) {
            int k = 16 + j * 4;
            V c = larger(r[k + 1].xyz, {});
            float a = std::max({1.f, c.x, c.y, c.z});
            auto lamp = obj({{"type", "point"},
                             {"color", xyz(c / a)},
                             {"intensity", std::max(0.f, r[k + 1].w) * a},
                             {"extras", obj({{"radius", r[k].w},
                                             {"axisU", xyz(yUp(r[k + 2].xyz))},
                                             {"axisV", xyz(yUp(r[k + 3].xyz))}})}});
            // Lamps that shine one way: a sun far off, a cone and a panel. The node turns them.
            const float scale = r[k + 2].w, offset = r[k + 3].w;
            const bool sun = r[k].w < 0, aimed = sun || scale > 0;
            auto turn = [&](const Stage& s) {
                Stage t;
                const V right = s.rows[k + 2].xyz;
                t.rows[3].xyz = unit(sun ? -s.rows[k].xyz : cross(right, s.rows[k + 3].xyz));
                t.rows[1].xyz = sun ? geometry::tangent(t.rows[3].xyz) : unit(right);
                t.rows[2].xyz = cross(t.rows[1].xyz, t.rows[3].xyz);
                return rotation(t);
            };
            if (sun) {
                lamp["type"] = "directional";
                lamp["extras"] = obj({{"radius", -r[k].w}});
            } else if (aimed) {
                lamp["type"] = "spot";
                lamp["spot"] = Json::object();
                if (offset != 0) {
                    const float outer = std::clamp(-offset / scale, -1.f, 1.f);
                    lamp["spot"] = obj({{"innerConeAngle", std::acos(std::min(1.f, outer + 1 / scale))},
                                        {"outerConeAngle", std::acos(outer)}});
                    lamp["extras"] = obj({{"radius", r[k].w}});
                } else
                    lamp["extras"] = obj({{"radius", r[k].w},
                                          {"axisU", xyz({length(r[k + 2].xyz), 0, 0})},
                                          {"axisV", xyz({0, length(r[k + 3].xyz), 0})}});
            }
            sources.list.push_back(std::move(lamp));
            auto link = obj({{"KHR_lights_punctual", obj({{"light", j}})}});
            auto stand = obj({{"name", "Light " + std::to_string(j)}, {"extensions", link}});
            if (!sun)
                stand["translation"] = xyz(yUp(r[k].xyz));
            if (aimed) {
                const auto q = turn(poses[0].stage);
                stand["rotation"] = list({q[0], q[1], q[2], q[3]});
            }
            int dest = node(std::move(stand));
            std::vector<V> positions;
            std::vector<Quaternion> turns;
            for (auto i : order) {
                positions.push_back(yUp(poses[i].stage.rows[k].xyz));
                if (aimed)
                    turns.push_back(turn(poses[i].stage));
                if (turns.size() > 1 && std::inner_product(turns.back().begin(), turns.back().end(),
                                                           turns[turns.size() - 2].begin(), 0.f) < 0)
                    for (auto& part : turns.back())
                        part = -part;
            }
            if (!sun)
                transforms(dest, "translation", positions);
            if (aimed)
                transforms(dest, "rotation", turns);
        }
        used.insert("KHR_lights_punctual");
        doc["extensions"] = obj({{"KHR_lights_punctual", obj({{"lights", sources}})}});
    }
    void finish(std::ostream& out) {
        if (meshes.list.empty())
            throw runtime_error("GLB needs a mesh");
        doc["nodes"] = std::move(nodes);
        doc["scenes"] = list({obj({{"nodes", roots}})});
        doc["meshes"] = std::move(meshes);
        doc["materials"] = std::move(materials);
        doc["bufferViews"] = std::move(views);
        doc["accessors"] = std::move(access);
        doc["buffers"] = list({obj({{"byteLength", int(bin.size())}})});
        if (!channels.list.empty())
            doc["animations"] =
                list({obj({{"name", "Exposure"}, {"channels", channels}, {"samplers", samplers}})});
        if (!used.empty()) {
            doc["extensionsUsed"] = Json::array();
            for (auto& id : used)
                doc["extensionsUsed"].list.emplace_back(id);
        }
        auto text = doc.dump();
        while (text.size() % 4)
            text.push_back(' ');
        auto put = [&](u32 x) { out.write(reinterpret_cast<const char*>(&x), 4); };
        put(0x46546c67u);
        put(2);
        put(u32(28 + text.size() + bin.size()));
        put(u32(text.size()));
        put(0x4e4f534au);
        out.write(text.data(), std::streamsize(text.size()));
        put(u32(bin.size()));
        put(0x004e4942u);
        out.write(reinterpret_cast<const char*>(bin.data()), std::streamsize(bin.size()));
        if (!out)
            throw runtime_error("GLB write failed");
    }
};
} // namespace

void writeGlb(std::ostream& out, World& world, const Options& o, bool recordedTime) {
    if (o.frames > 121 || (o.shutter > 1 && o.frames > 1))
        throw runtime_error("Use one exposure or up to 121 one-phase animation frames for GLB");
    validateAssets(world);
    int count = o.frames > 1 ? o.frames : o.exposureTime == 0 ? 1 : o.shutter;
    std::vector<Pose> poses(count);
    std::vector<double> times;
    size_t bytes = world.fixed.vertices.size() * sizeof(Vertex) + world.fixed.faces.size() * sizeof(Face);
    for (int j = 0; j < count; ++j) {
        auto& p = poses[j];
        double sec =
            (o.frames > 1 ? double(o.start + j) : shutterTime(j, o.shutter, o.start, o.exposureTime)) / o.fps;
        world.animate(p, sec);
        validateStage(p.stage);
        validateMesh(p.moving, world.materials.size());
        bytes += p.moving.vertices.size() * sizeof(Vertex) + p.moving.faces.size() * sizeof(Face);
        if (bytes > (384ull << 20))
            throw runtime_error("Reduce GLB geometry or animation length");
        const auto& m = poses[0].moving;
        if (p.moving.vertices.size() != m.vertices.size() || p.moving.faces.size() != m.faces.size() ||
            (!m.faces.empty() &&
             std::memcmp(p.moving.faces.data(), m.faces.data(), m.faces.size() * sizeof(Face))) ||
            p.stage.rows[8].xyz.z != poses[0].stage.rows[8].xyz.z)
            throw runtime_error("GLB requires stable topology and light count");
        // A Stage can carry nonuniform subframes, including a retimed exposure.
        // Generated shots and explicit retiming use the requested frame grid.
        times.push_back(recordedTime ? double(p.stage.rows[8].xyz.x) : sec);
    }
    BinaryScene glb;
    glb.begin(times);
    glb.mesh(world, world.fixed, "Set");
    glb.mesh(world, poses.front().moving, "Action", &poses);
    glb.camera(poses, o);
    glb.lights(poses);
    glb.finish(out);
}
} // namespace forge
