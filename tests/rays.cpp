#include "gl.hpp"
#include "bvh.hpp"
#include <iostream>

using namespace forge;
using namespace forge::gl;
namespace {
struct Ray {
    float x, y, dx, dy;
    float dz = 1;
};
constexpr Ray probes[] = {{0, 0, 0, 0},
                          {0, 0, -0.f, 0},
                          {-.25f, 0, 0, 0},
                          {-.25f, .75f, 0, 0},
                          {-.25f, -.75f, 0, 0},
                          {1.f / 1024, 0, 0, 0},
                          {-1, -1, 0, 0},
                          {0, 1, 0, 0},
                          {0, 0, -1.e-21f, 0},
                          {0, 0, 1.e-21f, 0},
                          {-.125f, 0, .0625f, 0},
                          {.125f, 0, -.0625f, 0},
                          {-.5f, 0, 0, 0},
                          {0, -1, 0, 0},
                          {-.25f, -1, 0, -1.e-5f},
                          {-.25f, -1, 0, 1.e-5f},
                          {0, 0, 1.e-28f, 0},
                          {-.3f, 0, 1.e-31f, 0},
                          {-.3f, 0, -1.e-31f, 0},
                          {.5f, 0, 1.e-31f, 0},
                          {0, 0, -1.e-28f, 0},
                          {0, 0, 0, .1762991100549698f, .9843366742134094f}};
constexpr int N = sizeof(probes) / sizeof(probes[0]);
void test(bool packed, int count, const std::filesystem::path& root, bool separate, bool gap = false,
          bool dynamic = false) {
    Program program;
    program.compile(root, {"shaders/common.glsl", "shaders/intersect.glsl", "tests/rays.glsl"},
                    std::string(packed ? "#define PACKED_LEAVES 1\n" : "") +
                        (separate ? "#define SPLIT_ATTRIBUTES 1\n" : ""));
    program.use();
    glUniform1i(3, dynamic ? 2 : 0);
    Mesh m;
    m.vertices = {{{-1, -1, 2}, {0, 0, 1}}, {{0, -1, 2}, {0, 0, 1}}, {{0, 1, 2}, {0, 0, 1}}};
    m.faces.assign(count, Face{0, 1, 2, 0});
    std::array<Ray, N> inputs{};
    std::copy(std::begin(probes), std::end(probes), inputs.begin());
    if (gap) {
        // Reconstructing 0.1 from A + (B - A) leaves a crack between the faces.
        constexpr float x = .1f;
        m.vertices = {{{-2, -1, 2}, {0, 0, 1}},
                      {{x, -1, 2}, {0, 0, 1}},
                      {{x, 1, 2}, {0, 0, 1}},
                      {{2, -1, 2}, {0, 0, 1}}};
        m.faces = {{0, 1, 2, 0}, {3, 2, 1, 0}};
        float below = x, above = x;
        for (int i = 0; i < N; ++i) {
            inputs[i] = {i % 2 == 0 ? below : above, 0, 0, 0};
            if (i % 2 == 0)
                above = std::nextafter(above, 1.f);
            else
                below = std::nextafter(below, 0.f);
        }
    }
    Hierarchy h(separate), empty(separate);
    h.build(m, {Material{}}, packed);
    Buffer buffers[8];
    empty.build(Mesh{}, {Material{}}, packed);
    for (int base : {0, 3}) {
        auto& mesh = (base != 0) == dynamic ? h : empty;
        buffers[base].upload(base, mesh.nodes);
        if (separate) {
            buffers[base + 1].upload(base + 1, mesh.geometry);
            buffers[base + 2].upload(base + 2, mesh.shading);
        } else {
            buffers[base + 1].upload(base + 1, mesh.triangles);
            buffers[base + 2].upload(base + 2, mesh.attrib);
        }
    }
    buffers[6].put(6, nullptr, 64);
    Stage rays{};
    for (int j = 0; j < N; ++j) {
        auto& r = inputs[j];
        rays.rows[16 + 4 * j] = {{r.x, r.y, 0}, 0};
        rays.rows[17 + 4 * j] = {{r.dx, r.dy, r.dz}, 0};
    }
    buffers[7].put(7, &rays, sizeof(rays));
    Texture out;
    out.make(6, N, 1, GL_RGBA32F);
    out.image(0);
    dispatch(N, 1);
    std::array<float, 4 * N> pixels{};
    out.read(pixels.data(), GL_RGBA, GL_FLOAT);
    check("ray regression");
    for (int i = 0; i < N; ++i) {
        auto& r = inputs[i];
        double x = r.x + 2. * r.dx / r.dz, y = r.y + 2. * r.dy / r.dz;
        // Analytic intersection with the closed half triangle in the plane z=2.
        bool expected = gap || (count > 0 && x >= -1. && x <= 0. && y >= -1. && y <= 2. * x + 1.);
        auto at = pixels.data() + 4 * i;
        if (std::abs(at[0] - (expected ? 2.f / r.dz : -1.f)) > .00001f || at[1] != float(expected) ||
            at[2] != 0.f || at[3] != 1.f) {
            std::cerr << "Ray " << i << ", expected " << int(expected) << ", actual t=" << at[0]
                      << " shadow=" << at[1] << " packed=" << packed << " count=" << count << " gap=" << gap
                      << " dynamic=" << dynamic << "\n";
            throw std::runtime_error("Incorrect hit or shadow");
        }
    }
}
} // namespace
int main(int argc, char** argv) {
    try {
        if (argc != 2)
            throw std::runtime_error("Pass source root");
        Context glContext;
        glContext.initialize();
        for (bool separate : {false, true})
            for (auto packed : {false, true}) {
                for (int count : {0, 1, 63, 64, 65, 4096})
                    test(packed, count, argv[1], separate);
                for (auto dynamic : {false, true})
                    test(packed, 2, argv[1], separate, true, dynamic);
            }
        std::cout << N * 32 << " ray cases passed, including visibility and near occlusion\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
