// SPDX-License-Identifier: MIT
// Compare the native build and update paths on trusted benchmark inputs only.
#include "bvh.hpp"
#include <chrono>
#include <fstream>
#include <iostream>

using namespace forge;
using Clock = std::chrono::steady_clock;

namespace {
template <class T> void put(std::ofstream& out, const std::vector<T>& rows) {
    out.write(reinterpret_cast<const char*>(rows.data()), std::streamsize(rows.size() * sizeof(T)));
}

void dump(std::ofstream& out, const Hierarchy& h) {
    static_assert(sizeof(Hierarchy::Ref) == 40);
    put(out, std::vector<u32>{u32(h.nodes.size()), u32(h.refs.size()), u32(h.maxDepth)});
    put(out, h.nodes);
    put(out, h.refs);
    put(out, h.triangles);
    put(out, h.attrib);
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2 && argc != 3)
        return 2;
    std::ifstream in(argv[1], std::ios::binary);
    World scene = readStream(in);
    std::vector<Mesh> meshes;
    meshes.push_back(std::move(scene.fixed));
    while (in.peek() != EOF) {
        Pose p;
        scene.animate(p, 0);
        meshes.push_back(std::move(p.moving));
    }
    std::ofstream out;
    if (argc == 3)
        out.open(argv[2], std::ios::binary);
    Hierarchy fixed, central, moving;
    for (int rep = 0; rep < (argc == 3 ? 1 : 3); ++rep) {
        for (size_t i = 0; i < meshes.size(); ++i) {
            for (int update = 0; update <= (i >= 2); ++update) {
                auto& h = i == 0 ? fixed : i == 1 || update ? central : moving;
                auto& m = meshes[i];
                auto start = Clock::now();
                if (update) {
                    if (!h.refit(m, scene.materials, true))
                        return 3;
                } else {
                    h.build(m, scene.materials, true);
                }
                auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
                std::cout << rep << " " << i << " " << update << " " << m.faces.size() << " " << h.nodes.size()
                          << " " << h.maxDepth << " " << ns << "\n";
                if (argc == 3)
                    dump(out, h);
            }
        }
    }
    if (argc == 3) {
        out.close();
        if (!out)
            return 4;
    }
}
