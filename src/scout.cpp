// SPDX-License-Identifier: MIT
#include "film.hpp"

namespace forge::film {
namespace {
// This is a geometric warning, not a visibility proof. Trace through the
// intervening static set only. Leave the actor, glass, and cutouts out of it.
bool nearSet(const Hierarchy& tree, const std::vector<Material>& materials, V o, V d, float limit) {
    int stack[45] = {}, n = 1;
    while (n > 0) {
        const auto& node = tree.nodes[stack[--n]];
        float first = .00001f, last = limit;
        for (int j = 0; j < 3; ++j) {
            if (std::abs(d[j]) < 1.e-10f) {
                if (o[j] < node.lo[j] || o[j] > node.hi[j])
                    last = -1;
                continue;
            }
            float a = (node.lo[j] - o[j]) / d[j], b = (node.hi[j] - o[j]) / d[j];
            first = std::max(first, std::min(a, b));
            last = std::min(last, std::max(a, b));
        }
        if (first > last)
            continue;
        if (node.count < 0) {
            stack[n++] = node.offset;
            stack[n++] = node.offset + 1;
            continue;
        }
        for (int j = node.offset; j < node.offset + node.count; ++j) {
            auto& m = materials[tree.attrib[j].mat & 8191u];
            if (m.kind == 3 || m.kind == 7 || (m.maps[0] >= 0 && m.cutoff > .001f))
                continue;
            const auto& tri = tree.triangles[j];
            V a = tri.b - tri.a, b = tri.c - tri.a, q = cross(d, b), s = o - tri.a;
            float det = dot(a, q);
            if (std::abs(det) < 1.e-10f)
                continue;
            float u = dot(s, q) / det;
            V h = cross(s, a);
            float v = dot(d, h) / det;
            if (u < 0 || v < 0 || u + v > 1)
                continue;
            float t = dot(b, h) / det;
            if (t > .00001f && t < limit)
                return true;
        }
    }
    return false;
}
int blocked(const Stage& camera, const Hierarchy& tree, const World& w, float aspect) {
    const auto& row = camera.rows;
    float width = 36.f / row[0].w;
    int hits = 0;
    for (int y = -2; y <= 2; ++y)
        for (int x = -4; x <= 4; ++x) {
            V d = row[3].xyz + row[1].xyz * (.065f * x * width) + row[2].xyz * (.124f * y * width * aspect);
            hits += nearSet(tree, w.materials, row[0].xyz, d, .55f * row[1].w);
        }
    return (hits * 100 + 22) / 45;
}
} // namespace

Json scout(const Timeline& movie, const Shot& shot, int first, int end) {
    std::shared_ptr<std::istream> keep;
    auto world = movie.open(shot, keep);
    Hierarchy tree;
    tree.build(world.fixed, world.materials, false);
    tree.releaseScratch();
    const float aspect = float(movie.height) / movie.width;
    int count = std::min(end - first, 33);
    int worst = 0, index = first, hidden = 0, firstHidden = -1;
    // Keep only small pose records. Test alternative zooms against all sampled views,
    // regenerating neither actor meshes nor GPU images.
    struct View {
        int frame;
        Stage camera;
    };
    std::vector<View> views;
    Pose pose;
    float worstPixels = 0;
    for (int j = 0; j < count; ++j) {
        int f = first + int(std::round((end - first - 1) * double(j) / std::max(1, count - 1)));
        pose.stage = {};
        pose.moving.faces.clear();
        pose.moving.vertices.clear();
        world.animate(pose, shot.tick(f) / double(movie.fps));
        // Measure the actual pose with the inverse pinhole projection. This
        // checks screen position independently of the rotation used to aim.
        if (shot.track != -1) {
            Sample s = shot.sample(shot.tick(f), movie.fps);
            auto& r = pose.stage.rows;
            if (shot.track == -4) {
                s.point = shot.detail(pose.moving);
                if (shot.hidden(world, pose)) {
                    if (hidden == 0)
                        firstHidden = f;
                    ++hidden;
                }
            }
            // A drawn shot follows the lamp of the drawing on screen.
            Pose drawing;
            if (shot.drawn && shot.track != -4)
                world.animate(drawing, shot.drawing(shot.tick(f)) / double(movie.fps));
            V rel = s.subject(shot.drawn && shot.track != -4 ? drawing.stage : pose.stage) - r[0].xyz;
            float depth = dot(rel, r[3].xyz);
            if (!(depth > 0))
                throw std::runtime_error("Tracked point behind camera");
            float scale = r[0].w * movie.width / (36.f * depth);
            float dx = dot(rel, r[1].xyz) * scale - (s.u - .5f) * movie.width;
            float dy = dot(rel, r[2].xyz) * scale - (.5f - s.v) * movie.height;
            worstPixels = std::max(worstPixels, std::hypot(dx, dy));
        }
        views.push_back({f, pose.stage});
        int pct = blocked(pose.stage, tree, world, aspect);
        if (pct > worst) {
            index = f;
            worst = pct;
        }
    }
    Json q = Json::object();
    q["views"] = count;
    if (shot.track == -4) {
        Json detail = Json::object();
        detail["surface"] = shot.pin.moving ? "moving" : "fixed";
        detail["scale"] = std::round(double(shot.pin.magnification) * 10000.) / 10000.;
        detail["hidden"] = hidden;
        detail["checked"] = count;
        if (hidden)
            detail["first_hidden"] = firstHidden;
        q["macro"] = std::move(detail);
    }
    if (shot.track != -1)
        q["error"] = double(worstPixels);
    if (worst >= 33) {
        q["shot"] = shot.name;
        q["frame"] = index;
        q["percent"] = worst;
        // A camera pointed at a tracked target or with a focus offset may have
        // a different pivot than the dolly. Avoid guessing in those cases.
        if (shot.track == -1 && shot.focus.from == 1 && shot.focus.to == 1) {
            for (double factor : {1.06, 1.12, 1.2, 1.3, 1.45, 1.6}) {
                int peak = 0;
                for (auto v : views) {
                    auto& r = v.camera.rows;
                    if (shot.zoom.at(shot.tick(v.frame)) * factor > 32) {
                        peak = 100;
                        break;
                    }
                    r[0].xyz = r[0].xyz + r[3].xyz * (r[1].w * float(1 - 1 / factor));
                    r[1].w /= float(factor);
                    peak = std::max(peak, blocked(v.camera, tree, world, aspect));
                    if (peak >= 20)
                        break;
                }
                if (peak < 20) {
                    q["try_zoom_multiplier"] = factor;
                    q["predicted_peak"] = peak;
                    break;
                }
            }
        }
    }
    return q;
}
} // namespace forge::film
