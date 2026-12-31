#include "bvh.hpp"
#include "image.hpp"
#include "drawing.hpp"
#include "print.hpp"
#include "record.hpp"
#include <iostream>
#include <limits>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <cstring>
#include <tuple>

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
template <class T> bool equalBytes(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(T)));
}

void builders() {
    auto compare = [](const Mesh& m, const std::vector<Material>& mats) {
        for (bool packed : {false, true}) {
            Hierarchy a, b;
            a.build(m, mats, packed, Builder::Scalar);
            b.build(m, mats, packed, Builder::Auto);
            expect(a.maxDepth == b.maxDepth && equalBytes(a.nodes, b.nodes), "SIMD node bytes");
            expect(equalBytes(a.refs, b.refs) && equalBytes(a.triangles, b.triangles) &&
                       equalBytes(a.attrib, b.attrib),
                   "SIMD triangle or attribute bytes");
            if (!m.faces.empty()) {
                expect(a.refit(m, mats, packed) && b.refit(m, mats, packed), "refit after SIMD build");
                expect(equalBytes(a.nodes, b.nodes) && equalBytes(a.refs, b.refs), "SIMD refit changed");
            }
        }
    };
    expect(chooseBuilder(Builder::Scalar) == Builder::Scalar, "scalar override");
    if (chooseBuilder(Builder::Auto) == Builder::Scalar)
        reject([] { (void)chooseBuilder(Builder::Avx2); }, "unavailable SIMD requested");
    else
        expect(chooseBuilder(Builder::Avx2) == Builder::Avx2, "SIMD override");
    auto w = triangle();
    compare(Mesh{}, w.materials);
    u32 seed = 17;
    auto random = [&]() {
        seed = 1664525u * seed + 1013904223u;
        return float(int(seed >> 8) - 8388608) / 8388608.f;
    };
    // Empty and repeated bins, near the flat-axis threshold, signed zeros,
    // very different scales, identical centres and overflow leaf addresses.
    for (int n : {1, 2, 3, 4, 5, 8, 9, 10, 12, 16, 63, 64, 65, 257, 2053}) {
        for (int variant = 0; variant < 13; variant++) {
            Mesh m;
            const float size = variant == 1 ? 1e-8f : variant == 2 ? 1e6f : variant == 3 ? 1e-30f : 1.f;
            for (u32 j = 0; j < u32(n); ++j) {
                V v{random(), random(), random()};
                if (variant >= 4 && variant <= 6)
                    v[variant - 4] = j % 2 ? 0.f : -0.f;
                if (variant == 7)
                    v = {float(j % 2), float(j % 3), float(j % 5)};
                if (variant == 8)
                    v = {float(j % 12), 0, 0};
                if (variant == 9)
                    v = {(j % 2) ? 0.f : -0.f, 0, -0.f};
                if (variant == 10)
                    v = {std::ldexp(1.f, -int(j % 65)), 0, 0};
                if (variant == 11)
                    v = {float(j % 3) * 1.e-8f, 0, 1e-8f};
                if (variant == 12)
                    v = {float(j % 7), float(j % 7), float(j % 7)};
                const V a = v * size;
                const V e = variant >= 7 ? V{} : V{size * .03f, 0, size * .02f};
                m.vertices.push_back({a, {0, 0, 1}});
                m.vertices.push_back({a + e, {0, 1, 0}});
                m.vertices.push_back({a - e, {1, 0, 0}});
                m.faces.push_back({j * 3, j * 3 + 1, j * 3 + 2, 0});
            }
            compare(m, w.materials);
        }
    }
    auto full = meridian();
    compare(full.fixed, full.materials);
    Pose p;
    for (double t : {0., .125, 1.9, 3.8}) {
        full.animate(p, t);
        compare(p.moving, full.materials);
    }
    std::cout << "Builder reference checks with "
              << (chooseBuilder(Builder::Auto) == Builder::Avx2 ? "AVX2" : "scalar fallback") << "\n";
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
void stages() {
    // The drawn path asks for the stage alone while a drawing is held. One bit off and the camera jumps.
    std::istringstream model("v -1 0 0\nv 1 0 0\nv 0 0 1\nf 1 2 3\n");
    World worlds[] = {meridian(), meridianStaticHub(), chronometer(), keeper(), kite(), eclipse(),
                      studio(readObj(model))};
    for (World& world : worlds)
        for (bool turned : {false, true}) {
            if (turned)
                reframe(world, 25, 1.3f);
            for (double seconds : {0., 1 / 24., 2.5, 61.7}) {
                Pose whole;
                Stage alone;
                world.animate(whole, seconds);
                world.stage(alone, seconds);
                expect(!std::memcmp(&whole.stage, &alone, sizeof alone), "a stage differs without its mesh");
            }
        }
}
void images() {
    std::array<u8, 1040> data{};
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = u8(i * 169 ^ (i * i >> 5));
    for (u32 start = 0; start < 8; ++start) {
        const auto* bytes = data.data() + start;
        u32 seed = ~0u - start * 0x9e3779b9u, c = seed;
        for (size_t n = 0; n <= 1024; ++n) {
            expect(c == pngCrc(bytes, n, seed), "CRC byte order or tail");
            c ^= bytes[n];
            for (int j = 0; j < 8; ++j)
                c = (c >> 1) ^ ((0u - (c & 1u)) & 0xedb88320u);
        }
    }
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

// One block of numbers of a record with its index.
struct Block {
    std::string bytes, index;
    template <class T>
    void put(const std::string& name, const char* kind, const std::string& shape,
             std::initializer_list<T> v) {
        bytes.resize((bytes.size() + 15) / 16 * 16);
        index += (index.empty() ? "\"" : ",\"") + name + "\":[" + std::to_string(bytes.size()) + ",\"" +
                 kind + "\",[" + shape + "]]";
        bytes.append(reinterpret_cast<const char*>(std::data(v)), v.size() * sizeof(T));
    }
    void save(const std::filesystem::path& path, const std::string& info) const {
        std::ofstream(path, std::ios::binary) << "{" << info << ",\"spis\":{" << index << "}}";
        std::ofstream(std::filesystem::path(path).replace_extension(".bin"), std::ios::binary) << bytes;
    }
};
// A recorded figure of one triangle: two bones, one shape on top of them, and nothing else in the set.
void records() {
    // The numbers of numpy.random.RandomState(11).normal(size=5).
    const float numbers[] = {1.7494547f, -.2860730f, -.4845651f, -2.6533186f, -.0082846f};
    const auto pen = pressure(11, 5);
    for (size_t i = 0; i < 5; ++i)
        expect(pen.size() == 5 && std::abs(pen[i] - numbers[i]) < 1e-6f, "the pen presses as in the record");
    // Five flakes of the sheet that NumPy and OpenCV make for 16 by 9 pixels, and the part three frames see.
    const auto sheet = paper(16, 9);
    expect(sheet.size() == 272 * 265, "the paper is larger than the picture");
    for (const auto& [x, y, flake] : {std::tuple{0, 0, .13243f},
                                      {271, 0, .54647f},
                                      {37, 100, .26640f},
                                      {271, 264, -1.48422f},
                                      {150, 200, .93733f}})
        expect(std::abs(sheet[size_t(y * 272 + x)] - flake) < 2e-5f, "the grain is the one of the record");
    expect(paperShift(0) == std::array{235, 37} && paperShift(40) == std::array{86, 116} &&
               paperShift(2386) == std::array{94, 39},
           "each frame shows its own part of the paper");
    namespace fs = std::filesystem;
    struct Folder {
        fs::path at = fs::temp_directory_path() / "tmp-forge-core-record";
        Folder() {
            for (auto name : {"aktorzy", "plotna", "ujecia"})
                fs::create_directories(at / name);
        }
        ~Folder() {
            std::error_code ignored;
            fs::remove_all(at, ignored);
        }
    } folder;
    auto many = [](const std::string& one, int n) {
        std::string s = "[" + one;
        for (int i = 1; i < n; ++i)
            s += "," + one;
        return s + "]";
    };
    Block actor;
    actor.put<float>("spoczynek", "float32", "3,3", {0, 0, 0, 1, 0, 0, 0, 0, 1});
    actor.put<u8>("kosci_nr", "uint8", "3,4", {0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0});
    actor.put<u8>("kosci_waga", "uint8", "3,4", {255, 0, 0, 0, 255, 0, 0, 0, 51, 204, 0, 0});
    actor.put<float>("uv", "float32", "3,2", {0, 0, 1, 0, 0, 1});
    actor.put<u32>("spaw", "uint32", "3", {0, 1, 2});
    actor.put<u32>("reprezentant", "uint32", "3", {0, 1, 2});
    actor.put<u32>("trojkaty", "uint32", "2,3", {0, 1, 2, 0, 2, 1});
    for (auto name : {"twarz", "glowa", "dlon"})
        actor.put<u8>(name, "uint8", "2", {0, 0});
    actor.put<std::int16_t>("pole", "int16", "2", {5, 6});
    actor.put<u8>("wagi_kresek", "uint8", "64,64", {});
    actor.bytes.resize(actor.bytes.size() + 4096);
    actor.put<u8>("tablica", "uint8", "1,4,4", {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    actor.save(folder.at / "aktorzy/a.json",
               "\"pola\":" + many("\"x\"", 64) + ",\"grupa\":" + many("0", 64) + ",\"rim\":" + many("1", 64) +
                   ",\"skoki\":" + many("[0,0,0]", 64) +
                   ",\"grupy\":[\"cialo\"],\"kosci\":[\"b\",\"c\"],\"swieci\":[],\"barwy\":{}");
    Block shape;
    shape.put<float>("ksztalt_srednia", "float32", "3,4", {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0});
    shape.put<float>("normalne_srednia", "float32", "3,4", {0, -1, 0, 0, 0, -1, 0, 0, 0, -1, 0, 0});
    shape.put<std::int8_t>("ksztalt_baza", "int8", "1,3,4", {0, 0, 0, 0, 0, 100, 0, 0, 0, 0, 50, 0});
    shape.put<std::int8_t>("normalne_baza", "int8", "0,3,4", {});
    shape.save(folder.at / "aktorzy/a-g.baza.json", "\"aktor\":\"a\"");
    // The second bone turns by a quarter around Z and rises by 2. Row 1 of the factors: zone 0 takes .01 of
    // the shape, zone 1 takes .02.
    Block shot;
    shot.put<float>("bones", "float32", "2,3,4",
                    {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 2});
    shot.put<float>("a.wsp_ksztalt", "float32", "2,2", {9, 9, .01f, .02f});
    shot.put<float>("a.wsp_normalne", "float32", "2,0", {});
    shot.put<float>("camera", "float32", "1,15", {0, -5, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 40, 0, 0});
    shot.put<u8>("hidden", "uint8", "1", {0x40}); // the oldest bit is the first triangle
    shot.put<u8>("tones", "uint8", "1,3,3", {255, 255, 255, 128, 128, 128, 0, 0, 0});
    const std::string info =
        R"("wersja": 2, "grupa": "g", "nieznane": [], "kulisy": [], "prace": [], "listy": [[]],
        "swiatla": [{"kier": [0, -1, 0], "punkt": null, "rim_kier": [0, 1, 0], "rim": null, "rim_szer": 0,
                     "swiatlo": [1, 1, 1], "cien": [0.5, 0.5, 0.5], "gleboki": null, "prog": 0,
                     "kreska": [0, 0, 0], "kreska_ile": 0, "rzucony": false}],
        "miejsca": [{"strony": [{"kulisy": []}]}],
        "sceny": [{"gruba": 1, "kreska": 1, "kontur": 1, "prog_glebi": 0.012, "sig_ton": 7, "wyspa": 0.003,
                   "poswiata": 0, "prog_poswiaty": 1, "ziarno": 0, "winieta": 0}],
        "chwile": [{"ob": [{"typ": "postac", "id": "A", "aktor": "a", "odk": 1, "pola": 0, "swiatlo": 0,
                            "glowa": [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0], "srodek": [0, 0, 0],
                            "kosci": "bones", "ukryte": "hidden", "tony": "tones"}]}],
        "tory": {"h": {"chwila": [0], "miejsce": [0], "prace": [0], "scena": [0], "swiatlo": [0],
                       "kamera": "camera"}})";
    const auto path = folder.at / "ujecia/s.json";
    shot.save(path, info);
    RecordOptions o;
    o.drawn = true;
    o.aspect = 2;
    World w = readRecord(path, o);
    Pose p;
    w.animate(p, 0);
    const auto& v = p.moving.vertices;
    auto close = [](V a, V b) { return length(a - b) < 1e-5f; };
    expect(p.ink && v.size() == 3 && p.moving.faces.size() == 1 && p.moving.faces[0].m == 5, "recorded mesh");
    expect(close(v[0].p, {}), "a vertex at rest");
    expect(close(v[1].p, {-2, 1, 2}), "shape, then bone"); // (1, .02 * 100, 0) turned and lifted
    expect(close(v[2].p, {0, 0, 1.5f + .8f * 2}), "two bones share a vertex"); // (0, 0, 1 + .01 * 50)
    expect(close(v[1].n, {1, 0, 0}), "the normal turns with the bone");
    expect(close(p.stage.rows[0].xyz, {0, -5, 0}) &&
               std::abs(p.stage.rows[0].w - 9 / std::tan(20 * 3.14159265f / 180)) < 1e-3f,
           "the angle of the camera is the one over the height");
    o.drawn = false;
    World traced = readRecord(path, o);
    Pose q;
    traced.animate(q, 0);
    expect(!q.ink && q.moving.faces.size() == 1 && close(q.moving.vertices[1].p, v[1].p), "the traced mesh");
    o.drawn = true;
    o.start = 1;
    reject([&] { (void)readRecord(path, o); }, "a frame past the end of the shot");
    o.start = 0;
    // Two frames of one drawing. The camera walks up to a wall and turns to a second one, so the first frame
    // needs less of the paintings than the shot does, and must get the same all the same.
    auto change = [](std::string& text, const std::string& from, const std::string& to) {
        text.replace(text.find(from), from.size(), to);
    };
    auto walk = info;
    change(walk, R"("kulisy": [], "prace")",
           R"("kulisy": [{"id": "wall", "O": [0, 1, 0], "U": [1, 0, 0], "V": [0, 0, 1], "B": [-1, 1, -1, 1],
                          "ton": [1, 1, 1], "kr": 1, "tol": 0},
                         {"id": "door", "O": [9, -0.5, 0], "U": [0, -1, 0], "V": [0, 0, 1], "B": [-1, 1, -1, 1],
                          "ton": [1, 1, 1], "kr": 1, "tol": 0}], "prace")");
    change(walk, R"({"kulisy": []})", R"({"kulisy": [0, 1]})");
    change(walk, R"("chwila": [0], "miejsce": [0], "prace": [0], "scena": [0], "swiatlo": [0])",
           R"("chwila": [0, 0, 0], "miejsce": [0, 0, 0], "prace": [0, 0, 0], "scena": [0, 0, 0],
              "swiatlo": [0, 0, 0])");
    change(walk, R"("camera"})", R"("walk"})");
    shot.put<float>("walk", "float32", "3,15",
                    {0, -5, 0, 1, 0,  0, 0, 0, 1, 0, 1, 0,  40, 0, 0, 0, .5f, 0, 1, 0,  0, 0, 0,
                     1, 0,  1, 0, 40, 0, 0, 0, 0, 0, 0, -1, 0,  0, 0, 1, 1,   0, 0, 40, 0, 0});
    const auto moving = folder.at / "ujecia/t.json";
    shot.save(moving, walk);
    std::ofstream(folder.at / "plotna.json")
        << R"({"wall": {"W": [-1, 1, -1, 1]}, "door": {"W": [-1, 1, -1, 1]}})";
    for (auto name : {"wall.png", "door.png"})
        std::ofstream(folder.at / "plotna" / name) << "x";
    o.height = 8;
    o.decode = [](const std::vector<u8>&) { return Picture{128, 128, std::vector<u8>(128 * 128 * 4, 255)}; };
    auto piece = [&](int start, int frames, int frame) {
        o.start = start;
        o.frames = frames;
        World part = readRecord(moving, o);
        Pose shown;
        part.animate(shown, frame / 24.);
        return std::pair{std::move(part), std::move(shown)};
    };
    const auto [alone, first] = piece(0, 1, 0);
    const auto [whole, again] = piece(0, 3, 0);
    expect(first.ink->cards.size() == 1 && first.ink->cards[0].picture->width == 128 &&
               again.ink->cards[0].picture->width == 128,
           "a painting keeps its size however many frames are asked for");
    o.drawn = false;
    const auto [some, x] = piece(0, 1, 0);
    const auto [all, y] = piece(0, 3, 0);
    auto equal = [](const auto& a, const auto& b) {
        return a.size() == b.size() && !std::memcmp(a.data(), b.data(), a.size() * sizeof a[0]);
    };
    expect(equal(some.fixed.vertices, all.fixed.vertices) && equal(some.fixed.faces, all.fixed.faces) &&
               some.fixed.faces.size() > 2 * 40 * 40 && some.textures == all.textures,
           "the traced set is the one of the whole shot");
    expect(equal(some.materials, all.materials) && equal(x.moving.vertices, y.moving.vertices),
           "the traced frame does not depend on its neighbours");
    o = {};
    o.drawn = true;
    o.aspect = 2;
    auto broken = info;
    broken.insert(broken.find("[[]]") + 2, "7");
    shot.save(path, broken);
    reject([&] { (void)readRecord(path, o); }, "a work that is not in the record");
}
} // namespace
int main() {
    try {
        builders();
        layout();
        tree();
        motionBounds();
        staticPartition();
        validation();
        importer();
        motion();
        orreryMotion();
        stages();
        images();
        records();
        std::cout << checks << " CPU checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "CPU test failed after " << checks << " checks: " << e.what() << '\n';
        return 1;
    }
}
