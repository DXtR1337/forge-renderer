#include "bvh.hpp"
#include "image.hpp"
#include <iostream>
#include <limits>
#include <sstream>
#include <cstring>

namespace {
using namespace forge;
int checks = 0;
void expect(bool pass, const char* message) {
    ++checks;
    if (!pass)
        throw std::runtime_error(message);
}
template <class F> void reject(F attempt, const char* message) {
    try {
        attempt();
    } catch (const std::runtime_error&) {
        ++checks;
        return;
    }
    throw std::runtime_error(message);
}
World triangle() {
    World w;
    w.material({1, 1, 1});
    w.fixed.vertices = {{{-1, 0, 0}, {0, 0, 1}}, {{1, 0, 0}, {0, 0, 1}}, {{0, 1, 0}, {0, 0, 1}}};
    w.fixed.faces = {{0, 1, 2, 0}};
    return w;
}
Pose pose() {
    Pose p;
    p.stage.camera({0, -4, 1}, {}, 45, 1.8f);
    p.stage.light({0, 0, 2}, {1, 1, 1}, 2, .22f);
    return p;
}
void layout() {
    auto w = triangle();
    Hierarchy h;
    for (int n : {0, 1, 63, 64, 65, 4096}) {
        w.fixed.faces.assign(n, Face{0, 1, 2, 0});
        h.build(w.fixed, w.materials, true);
        expect(h.triangles.size() == std::size_t(n), "triangle count");
        u32 token = u32(h.nodes.front().offset);
        expect((token & 0x80000000u) != 0, "leaf tag");
        expect(((token & 0x40000000u) != 0) == (n >= 64), "escape tag");
        if (n < 64)
            expect(((token >> 24u) & 63u) == u32(n) && !(token & 0xffffffu), "short count");
        else {
            auto escaped = h.nodes.at(token & 0x3fffffffu);
            expect(escaped.count == n && !escaped.offset, "escape is not the original leaf");
        }
        h.build(w.fixed, w.materials, false);
        expect(h.nodes.size() == 1 && h.nodes[0].count == n && h.nodes[0].offset == 0,
               "reference representation");
    }
    w.fixed.faces.resize(1);
    w.materials[0].maps[0] = 0;
    w.materials[0].cutoff = .51f;
    w.materials[0].kind = 7;
    w.fixed.faces[0].m = 0x127u << 13;
    h.build(w.fixed, w.materials);
    expect((h.triangles[0].na >> 30) == 3, "shadow flags");
    expect(h.attrib[0].mat == w.fixed.faces[0].m, "per-face tint bits");
    expect(h.triangles[0].nb == (h.triangles[0].na & 0x3fffffffu), "visibility overwrote a normal");
}
void tree() {
    auto w = triangle();
    w.fixed = {};
    for (int i = 0; i < 701; i++) {
        float x = i * .137f;
        u32 k = u32(w.fixed.vertices.size());
        for (V v : {V{x, 0, 0}, V{x + .1f, 0, 0}, V{x, .1f, 0}})
            w.fixed.vertices.push_back({v, {0, 0, 1}});
        w.fixed.faces.push_back({k, k + 1, k + 2, 0});
    }
    Hierarchy a, b;
    a.build(w.fixed, w.materials, false);
    b.build(w.fixed, w.materials, true);
    expect(a.nodes.size() == b.nodes.size() && a.maxDepth <= 43, "BVH depth or node count");
    std::vector<int> visited(w.fixed.faces.size(), 0);
    std::function<void(int)> visit = [&](int k) {
        auto& v = a.nodes.at(k);
        auto& enc = b.nodes.at(k);
        if (v.count < 0) {
            expect(enc.offset == v.offset && v.offset > k, "child descriptor");
            for (int child : {v.offset, v.offset + 1}) {
                auto& t = a.nodes.at(child);
                for (int j = 0; j < 3; j++)
                    expect(v.lo[j] <= t.lo[j] && v.hi[j] >= t.hi[j], "bounds lost part of a child");
                visit(child);
            }
        } else {
            expect(int(u32(enc.offset) & 0xffffffu) == v.offset, "wrong leaf address");
            for (int j = 0; j < v.count; j++) {
                int idx = v.offset + j;
                visited.at(a.refs.at(idx).idx)++;
                expect(a.refs[idx].idx == b.refs[idx].idx, "packing changed primitive order");
            }
        }
    };
    visit(0);
    for (int n : visited)
        expect(n == 1, "lost or duplicated primitive");
}
void motionBounds() {
    // Include a very large coincident leaf beside ordinary short leaves.
    for (bool packed : {false, true}) {
        auto w = triangle();
        auto& m = w.fixed;
        m.faces.assign(70, Face{0, 1, 2, 0});
        for (u32 j = 1; j <= 17; ++j) {
            for (int i = 0; i < 3; ++i) {
                auto v = m.vertices[i];
                v.p.x += 4.f * j;
                m.vertices.push_back(v);
            }
            m.faces.push_back({3 * j, 3 * j + 1, 3 * j + 2, 0});
        }
        Hierarchy h;
        expect(!h.refit(m, w.materials, packed), "refit without tree");
        h.build(m, w.materials, packed);
        auto topology = h.nodes;
        w.materials[0].kind = 7;
        for (auto& v : m.vertices) {
            v.p.x *= -3;
            v.p.z = 1.f + v.p.x;
            v.u = .8f;
        }
        std::swap(m.faces.front(), m.faces.back());
        expect(!h.refit(m, w.materials, !packed), "refit changed encoding");
        expect(h.refit(m, w.materials, packed), "valid refit rejected");
        expect(topology.size() == h.nodes.size(), "refit changed tree size");
        int escapes = 0;
        for (size_t i = 0; i < h.nodes.size(); ++i) {
            auto& n = h.nodes[i];
            expect(n.offset == topology[i].offset && n.count == topology[i].count, "topology drift");
            auto inside = [&](V x) {
                for (int a = 0; a < 3; ++a)
                    expect(n.lo[a] <= x[a] && x[a] <= n.hi[a], "stale refit bound");
            };
            if (n.count < 0) {
                for (int k : {n.offset, n.offset + 1}) {
                    inside(h.nodes.at(k).lo);
                    inside(h.nodes.at(k).hi);
                }
            } else {
                u32 offset = u32(n.offset);
                if (offset >> 30 == 3) {
                    ++escapes;
                    offset = u32(h.nodes.at(offset & 0x3fffffffu).offset);
                }
                for (int j = 0; j < n.count; ++j) {
                    auto k = (offset & 0xffffffu) + j;
                    auto f = m.faces.at(h.refs.at(k).idx);
                    auto tri = h.triangles.at(k);
                    inside(m.vertices.at(f.a).p);
                    inside(m.vertices.at(f.b).p);
                    inside(m.vertices.at(f.c).p);
                    expect(square(tri.a - m.vertices.at(f.a).p) == 0.f && tri.na >> 30 == 1 &&
                               h.attrib.at(k).bu == .8f,
                           "stale triangle data");
                }
            }
        }
        expect((escapes > 0) == packed, "missing escaped leaf");
        m.faces[0].a = 100000;
        reject([&] { h.refit(m, w.materials, packed); }, "unvalidated refit");
        m.faces[0].a = 0;
        m.faces.pop_back();
        expect(!h.refit(m, w.materials, packed), "missing face");
        m.faces.push_back({0, 1, 2, 0});
        h.releaseScratch();
        expect(!h.refit(m, w.materials, packed), "refit after scratch release");
    }
}
void splitStreams() {
    auto w = triangle();
    w.materials[0].kind = 3;
    w.materials[0].maps[0] = 0;
    w.materials[0].cutoff = .5f;
    w.fixed.vertices[1].u = .7f;
    w.fixed.faces.assign(65, Face{0, 1, 2, 0});
    w.fixed.faces[2].m = 22u << 13;
    Hierarchy packed, separate(true);
    for (int i = 0; i < 2; ++i) {
        if (i == 0) {
            packed.build(w.fixed, w.materials);
            separate.build(w.fixed, w.materials);
        } else {
            w.fixed.vertices[0].p.x += .25f;
            w.fixed.vertices[1].n = {0, 1, 0};
            expect(packed.refit(w.fixed, w.materials) && separate.refit(w.fixed, w.materials),
                   "stream refit");
        }
        expect(separate.triangles.empty() && separate.attrib.empty(), "duplicate buffers");
        expect(separate.count() == packed.count(), "split face count");
        for (size_t j = 0; j < separate.count(); ++j) {
            auto& t = packed.triangles[j];
            auto& v = separate.geometry[j];
            auto& s = separate.shading[j];
            expect(square(t.a - v.a) + square(t.b - v.b) + square(t.c - v.c) == 0.f, "split vertices");
            expect(t.na == s.na && t.nb == s.nb && t.nc == s.nc, "split normals and flags");
            expect(!std::memcmp(&packed.attrib[j], &s.data, sizeof(Data)), "split attributes");
        }
    }
}
void staticPartition() {
    auto base = meridian();
    auto hub = meridianStaticHub();
    size_t from = base.fixed.faces.size();
    expect(hub.fixed.faces.size() > from, "missing hub");
    // Compare the actual triangle multiset, including normals, UVs and material IDs.
    auto records = [](const Mesh& fixed, const Mesh& moving, size_t start) {
        std::vector<std::array<unsigned char, 3 * sizeof(Vertex) + sizeof(u32)>> result;
        for (auto m : {&fixed, &moving}) {
            for (size_t i = m == &fixed ? start : 0; i < m->faces.size(); ++i) {
                auto f = m->faces[i];
                auto dst = result.emplace_back().data();
                for (auto k : {f.a, f.b, f.c}) {
                    std::memcpy(dst, &m->vertices.at(k), sizeof(Vertex));
                    dst += sizeof(Vertex);
                }
                std::memcpy(dst, &f.m, sizeof(f.m));
            }
        }
        std::sort(result.begin(), result.end());
        return result;
    };
    for (double t : {0., .72, 4.77}) {
        Pose a, b;
        base.animate(a, t);
        hub.animate(b, t);
        expect(!std::memcmp(&a.stage, &b.stage, sizeof(Stage)), "hub changed camera or lights");
        expect(records(base.fixed, a.moving, from) == records(hub.fixed, b.moving, from),
               "hub geometry drift");
    }
}
void validation() {
    auto w = triangle();
    auto bad = w.fixed;
    bad.faces[0].m = 1;
    reject([&] { validateMesh(bad, 1); }, "material bound");
    bad = w.fixed;
    bad.faces[0].a = 3;
    reject([&] { validateMesh(bad, 1); }, "vertex bound");
    bad = w.fixed;
    bad.vertices[0].u = std::numeric_limits<float>::quiet_NaN();
    reject([&] { validateMesh(bad, 1); }, "NaN vertex");
    auto f = pose();
    f.stage.rows[8].xyz.z = 33;
    reject([&] { validateStage(f.stage); }, "light count");
    f = pose();
    f.stage.rows[1].xyz = f.stage.rows[2].xyz;
    reject([&] { validateStage(f.stage); }, "parallel basis");
    f = pose();
    f.stage.rows[0].w = 0;
    reject([&] { validateStage(f.stage); }, "zero lens");
    w.materials[0].maps[0] = 4096;
    reject([&] { validateAssets(w); }, "invalid texture layer");
    w.textures[1].emplace_back(256 * 256 * 4, u8{128});
    validateAssets(w);
    std::ostringstream stream(std::ios::binary);
    writeWorld(stream, w);
    writePose(stream, pose());
    auto all = stream.str();
    std::istringstream input(all, std::ios::binary);
    auto a = readStream(input);
    Pose frame;
    a.animate(frame, 0);
    expect(a.textures == w.textures && a.fixed.faces.size() == 1, "stream round trip");
    expect(frame.stage.rows[0].w == 45 && frame.stage.rows[8].xyz.z == 1, "camera round trip");
    expect(input.peek() == std::char_traits<char>::eof(), "unconsumed bytes");
    for (std::size_t n : std::array<std::size_t, 6>{0, 4, 36, 507, all.size() - 36, all.size() - 1}) {
        std::istringstream truncated(all.substr(0, n), std::ios::binary);
        reject(
            [&] {
                auto x = readStream(truncated);
                x.animate(frame, 0);
            },
            "truncated input");
    }
    all[0] = 0;
    std::istringstream magic(all);
    reject([&] { readStream(magic); }, "file signature");
    all[0] = 'A';
    all[4] = '\xff';
    all[5] = '\xff';
    std::istringstream bank(all);
    reject([&] { readStream(bank); }, "layer count");
}
void importer() {
    std::istringstream obj("v 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvt .1 .4\nvn 0 0 1\nusemtl gold\nf -4/1/1 "
                           "-3/1/1 -2/1/1 -1/1/1 # ccw\n");
    auto m = readObj(obj);
    expect(m.vertices.size() == 4 && m.faces.size() == 2 && m.faces[0].m == 1, "quad import");
    expect(m.vertices[2].p.z == 2 && m.vertices[1].n.y == -1 && m.vertices[0].v == .4f, "OBJ transform");
    for (auto face : {"f 1 2 4", "f 0 1 2", "f 3 2 -4", "f 1 2 2", "f 1 2", "f 1/1 2/1 3/1",
                      "f 1//2 2//2 3//2", "f 1 2#"}) {
        std::istringstream bad(std::string("v 0 0 0\nv 1 0 0\nv 0 1 0\n") + face);
        reject([&] { readObj(bad); }, "corrupt OBJ face");
    }
}
void motion() {
    for (int n : {1, 3, 5, 7, 9}) {
        expect(shutterTime(0, n, 95, .5) == 95, "first sample must be central");
        for (int spp = n; spp <= 256; ++spp) {
            double moment = 0;
            int total = 0;
            for (int phase = 0; phase < n; ++phase) {
                const int samples = shutterSamples(phase, n, spp);
                expect(samples >= spp / n && samples <= (spp + n - 1) / n, "unbalanced phase samples");
                moment += samples * shutterTime(phase, n, 0., 1.);
                total += samples;
            }
            expect(total == spp && std::abs(moment) < 1.e-10, "asymmetric shutter weights");
        }
        double sum = 0;
        for (int j = 0; j < n; ++j) {
            double t = shutterTime(j, n, 95, .5);
            expect(std::abs(t - 95.) < .25, "shutter support");
            sum += t;
        }
        expect(std::abs(sum / n - 95) < 1.e-10, "shutter centre");
    }
    // With five extra rays and nine phases, the nearest symmetric allocation
    // uses the centre and the pairs at one and four phase steps.
    constexpr int expected[] = {2, 2, 2, 1, 1, 1, 1, 2, 2};
    for (int k = 0; k < 9; ++k)
        expect(shutterSamples(k, 9, 14) == expected[k], "shutter second moment");
    for (auto builder : {meridian, eclipse}) {
        auto w = builder();
        validateAssets(w);
        validateMesh(w.fixed, w.materials.size());
        for (double t : {0., .0416666667, .8, 2., 4., 8., 12.5}) {
            Pose p;
            w.animate(p, t);
            validateMesh(p.moving, w.materials.size());
            validateStage(p.stage);
            expect(!p.moving.faces.empty(), "missing animation");
        }
    }
}
void orreryMotion() {
    // At a pole an axis-based tangent can flip a dial and its satellite.
    // Follow every vertex through the 8-second loop, including the final seam.
    auto world = meridian();
    Pose start, prior;
    world.animate(start, 0.);
    prior = start;
    for (int k = 1; k <= 192; ++k) {
        Pose next;
        world.animate(next, k / 24.);
        auto& current = next.moving.vertices;
        expect(current.size() == prior.moving.vertices.size(), "vertex correspondence");
        float maxStep = 0.f, closure = 0.f;
        for (size_t j = 0; j < current.size(); ++j) {
            maxStep = std::max(maxStep, square(current[j].p - prior.moving.vertices[j].p));
            if (k == 192)
                closure = std::max(closure, square(current[j].p - start.moving.vertices[j].p));
        }
        expect(maxStep < .125f * .125f, "discontinuous planet motion");
        expect(closure < 1.e-9f, "loop failed to close");
        prior = std::move(next);
    }
}
void images() {
    std::ostringstream png;
    writePng(png, 1, 1, {2, 3, 5, 255});
    expect(png.str().substr(1, 3) == "PNG", "PNG signature");
    std::ostringstream pfm;
    writePfm(pfm, 1, 2, {1, 2, 3, 4, 5, 6, 7, 8}, 2);
    std::string header = "PF\n1 2\n-1.0\n";
    auto file = pfm.str();
    expect(file.size() == header.size() + 24 && file.substr(0, header.size()) == header, "PFM header");
    float first = 0;
    std::memcpy(&first, file.data() + header.size(), 4);
    expect(first == 2.5f, "bottom-up linear PFM");
    expect(framePath("dir/name.png", 95, 2).generic_string() == "dir/name-000095.png", "sequence numbering");
    expect(framePath("still.png", 95, 1) == "still.png" && framePath("-", 2, 3) == "-", "single frame name");
}
} // namespace
int main() {
    try {
        layout();
        tree();
        motionBounds();
        splitStreams();
        staticPartition();
        validation();
        importer();
        motion();
        orreryMotion();
        images();
        std::cout << checks << " CPU checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "CPU test failed after " << checks << " checks: " << e.what() << '\n';
        return 1;
    }
}
