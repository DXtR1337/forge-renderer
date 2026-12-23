// SPDX-License-Identifier: MIT
#pragma once
#include "bvh.hpp"
#include <limits>
namespace forge {
// Host-only state. Reuse connectivity, never geometry, camera or lighting.
// A zero window is the legacy path. The default renderer does not use this object.
struct MotionWindow {
    int window = 0, last = -1, span = 0;
    double initial = 0., ratio = 1., limit = 1.12;
    bool refreshed = false, forced = false;
    // Unnormalised area cost of internal nodes plus triangle-weighted leaves,
    // normalised by the root area. Escape records duplicate a real leaf.
    static double cost(const Hierarchy& h) {
        if (h.triangles.empty() || h.nodes.empty())
            return 0.;
        auto area = [](const Node& n) {
            V d = n.hi - n.lo;
            return double(d.x) * d.y + double(d.y) * d.z + double(d.z) * d.x;
        };
        double root = area(h.nodes.front());
        if (!(root > 0.))
            return 0.;
        double total = 0.;
        for (auto& n : h.nodes) {
            if (n.count >= 0 && (u32(n.offset) >> 30) == 3u)
                continue;
            total += area(n) * (n.count < 0 ? 1 : n.count);
        }
        return total / root;
    }
    bool prepare(Hierarchy& live, const Mesh& mesh, const std::vector<Material>& materials, Builder builder,
                 int frame, int sub) {
        refreshed = forced = false;
        if (sub != 0) {
            if (live.refit(mesh, materials, true))
                return true;
            live.build(mesh, materials, true, builder);
            initial = 0.;
            return false;
        }
        const bool adjacent = last >= 0 && last != std::numeric_limits<int>::max() && frame == last + 1;
        last = frame;
        ratio = 1.;
        if (window > 1 && frame % window != 0 && adjacent && span < window && initial > 0. &&
            live.refit(mesh, materials, true)) {
            ratio = cost(live) / initial;
            if (ratio > 0. && ratio <= limit) {
                ++span;
                refreshed = true;
                return true;
            }
            forced = true;
        }
        live.build(mesh, materials, true, builder);
        initial = window > 1 ? cost(live) : 0.;
        span = 1;
        return false;
    }
};
} // namespace forge
