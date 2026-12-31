#include "geometry.hpp"
#include <charconv>
#include <sstream>
#include <unordered_map>

namespace forge {
namespace {
int indexOf(const std::string& field, std::size_t count) {
    int idx = 0;
    auto parsed = std::from_chars(field.data(), field.data() + field.size(), idx);
    if (parsed.ec != std::errc{} || parsed.ptr != field.data() + field.size() || idx == 0)
        throw std::runtime_error("Invalid OBJ index");
    int absolute = idx > 0 ? idx - 1 : int(count) + idx;
    if (absolute < 0 || std::size_t(absolute) >= count)
        throw std::runtime_error("OBJ index out of range");
    return absolute;
}
std::array<std::string, 3> fields(const std::string& ref) {
    auto a = ref.find('/');
    if (a == std::string::npos)
        return {{ref, "", ""}};
    auto b = ref.find('/', a + 1);
    if (b == std::string::npos)
        return {{ref.substr(0, a), ref.substr(a + 1), ""}};
    return {{ref.substr(0, a), ref.substr(a + 1, b - a - 1), ref.substr(b + 1)}};
}
// Material IDs correspond to the studio palette in studio(). No sidecar files are opened.
u32 palette(std::string name) {
    if (name == "gold")
        return 1;
    if (name == "ceramic")
        return 2;
    if (name == "onyx")
        return 3;
    if (name == "silver")
        return 4;
    if (name == "glass")
        return 5;
    if (name == "light")
        return 6;
    if (name == "copper")
        return 7;
    return 0;
}
} // namespace
Mesh readObj(std::istream& in, bool yUp) {
    std::vector<V> positions, normals, uv;
    Mesh mesh;
    std::vector<Vertex> polygon;
    std::string line, op, ref;
    u32 material = 0;
    int lineno = 0;
    try {
        while (std::getline(in, line)) {
            ++lineno;
            if (line.size() > 1048576)
                throw std::runtime_error("OBJ line too long");
            auto comment = line.find('#');
            if (comment != std::string::npos)
                line.resize(comment);
            std::istringstream row(line);
            if (!(row >> op))
                continue;
            if (op == "v" || op == "vn" || op == "vt") {
                V v;
                if (!(row >> v.x >> v.y) || (op != "vt" && !(row >> v.z)) || !std::isfinite(square(v)))
                    throw std::runtime_error("Invalid OBJ vector");
                if (op != "vt" && yUp)
                    v = {v.x, -v.z, v.y};
                if (op == "v")
                    positions.push_back(v);
                else if (op == "vn")
                    normals.push_back(unit(v));
                else
                    uv.push_back(v);
                if (positions.size() + normals.size() + uv.size() > 30000000)
                    throw std::runtime_error("OBJ too large");
            } else if (op == "usemtl") {
                if (!(row >> ref))
                    throw std::runtime_error("Missing material name");
                material = palette(ref);
            } else if (op == "f") {
                polygon.clear();
                while (row >> ref) {
                    auto parts = fields(ref);
                    Vertex v{};
                    v.p = positions[indexOf(parts[0], positions.size())];
                    if (!parts[1].empty()) {
                        auto t = uv[indexOf(parts[1], uv.size())];
                        v.u = t.x;
                        v.v = t.y;
                    }
                    if (!parts[2].empty())
                        v.n = normals[indexOf(parts[2], normals.size())];
                    polygon.push_back(v);
                }
                const auto n = polygon.size();
                if (n < 3 || n > 4096)
                    throw std::runtime_error("Invalid OBJ polygon length");
                auto normal = unit(cross(polygon[1].p - polygon[0].p, polygon[2].p - polygon[0].p));
                for (std::size_t i = 0; i < n; ++i) {
                    V a = polygon[i].p, b = polygon[(i + 1) % n].p, c = polygon[(i + 2) % n].p;
                    if (dot(cross(b - a, c - b), normal) < 0)
                        throw std::runtime_error("Triangulate concave faces before import");
                    if (square(polygon[i].n) == 0)
                        polygon[i].n = normal;
                }
                if (mesh.vertices.size() + n > 20000000 || mesh.faces.size() + n - 2 > 16000000)
                    throw std::runtime_error("OBJ mesh too large");
                u32 start = static_cast<u32>(mesh.vertices.size());
                mesh.vertices.insert(mesh.vertices.end(), polygon.begin(), polygon.end());
                for (u32 j = 2; j < n; ++j)
                    mesh.faces.push_back({start, start + j - 1, start + j, material});
            }
        }
    } catch (const std::exception& e) {
        throw std::runtime_error("OBJ line " + std::to_string(lineno) + " | " + e.what());
    }
    if (in.bad() || mesh.faces.empty())
        throw std::runtime_error("No readable OBJ faces");
    validateMesh(mesh, 8);
    V lo = mesh.vertices.front().p, hi = lo;
    for (auto& q : mesh.vertices) {
        lo = smaller(lo, q.p);
        hi = larger(hi, q.p);
    }
    V span = hi - lo;
    float maxExtent = std::max({span.x, span.y, span.z});
    if (!(maxExtent > 1e-8f))
        throw std::runtime_error("Model has no extent");
    V center{(hi.x + lo.x) * .5f, (hi.y + lo.y) * .5f, lo.z};
    for (auto& q : mesh.vertices)
        q.p = (q.p - center) * (2.f / maxExtent);
    return mesh;
}
World studio(Mesh model) {
    using namespace geometry;
    World w;
    w.fixed = std::move(model);
    auto& g = w.fixed;
    float top = 0;
    for (auto& q : g.vertices)
        top = std::max(top, q.p.z);
    w.material({.238f, .343f, .395f}, .69f, .286f);
    w.material({.80f, .397f, .131f}, .886f, .21f, 2);
    w.material({.853f, .803f, .718f}, .019f, .224f);
    w.material({.014f, .024f, .046f}, .43f, .12f);
    w.material({.67f, .72f, .84f}, .968f, .222f);
    w.material({.045f, .089f, .131f}, .09f, .173f, 3);
    w.emitter({4.3f, 1.67f, .51f});
    w.material({.74f, .203f, .067f}, .86f, .29f, 2);
    auto slate = w.material({.024f, .041f, .058f}, .231f, .398f);
    auto line = w.emitter({.034f, .164f, .28f});
    rod(g, {0, 0, -.16f}, {}, 1.53f, slate, 144, 1.461f);
    ring(g, {0, 0, -.081f}, Z, 1.499f, .033f, .016f, line, 144);
    ring(g, {0, 0, -.131f}, Z, 1.518f, .057f, .035f, 4, 144);
    box(g, {0, 0, -.249f}, {170, 170, .161f}, slate);
    w.stage = [=](Stage& s, double sec) {
        float t = float(sec);
        V target = Z * (.48f * top);
        V eye = target + rotate({1.77f, -5.35f, 1.666f}, Z, tau * t / 8.f);
        s.camera(eye, target, 40, 2.1f, length(eye - target) - .23f);
        s.environment({.084f, .17f, .33f}, {.104f, .145f, .207f}, {.104f, .131f, .19f}, .008f, 1.118f, .13f,
                      {.127f, .157f, .227f}, {.039f, .034f, .031f});
        s.rows[8].xyz.x = t;
        s.softbox({-2, -2, 4.7f}, target, {1, .85f, .71f}, 36, 3.8f, 1.6f);
        s.softbox({1, 3.42f, 2.12f}, target, {.16f, .67f, 1.f}, 45, 1.5f, 2.8f);
        s.softbox({3.66f, -2, .93f}, target, {1, .511f, .24f}, 8, .8f, 3.4f);
    };
    w.animate = [stage = w.stage](Pose& pose, double sec) { stage(pose.stage, sec); };
    return w;
}
} // namespace forge
