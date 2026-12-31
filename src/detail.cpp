// SPDX-License-Identifier: MIT
#include "film.hpp"

namespace forge::film {
namespace {
// Material alpha at the picked barycentrics. Use the finest mip and repeat
// bilinear sampling like the texture bank. No GL context in plan or scout.
bool hole(const World& world, const Material& m, const Vertex& a, const Vertex& b, const Vertex& c, float u,
          float v) {
    if (m.cutoff <= .001f || m.maps[0] < 0.f)
        return false;
    const unsigned id = unsigned(m.maps[0]);
    const int size = 128 << (id >> 12);
    const auto& pixels = world.textures.at(id >> 12).at(id & 4095u);
    auto coord = [&](float p, float q, float r) {
        double t = double(p) * (1. - u - v) + double(q) * u + double(r) * v;
        return float((t - std::floor(t)) * size - .5);
    };
    float x = coord(a.u, b.u, c.u), y = coord(a.v, b.v, c.v);
    int i = int(std::floor(x)), j = int(std::floor(y));
    auto texel = [&](int s, int t) {
        return float(pixels.at(4 * ((t & (size - 1)) * size + (s & (size - 1))) + 3));
    };
    x -= i;
    y -= j;
    float low = (1.f - x) * texel(i, j) + x * texel(i + 1, j);
    float high = (1.f - x) * texel(i, j + 1) + x * texel(i + 1, j + 1);
    return low * (1.f - y) + high * y < 255.f * m.cutoff;
}
V interpolate(const Mesh& mesh, const Face& face, float u, float v) {
    return mesh.vertices.at(face.a).p * (1.f - u - v) + mesh.vertices.at(face.b).p * u +
           mesh.vertices.at(face.c).p * v;
}

bool intersectDetail(const World& world, const Pose& pose, V origin, V ray, float limit, Shot* target) {
    auto scan = [&](const Mesh& mesh, bool moving) {
        for (size_t i = 0; i < mesh.faces.size(); ++i) {
            const auto& f = mesh.faces[i];
            const auto& a = mesh.vertices.at(f.a);
            const auto& b = mesh.vertices.at(f.b);
            const auto& c = mesh.vertices.at(f.c);
            V e = b.p - a.p, g = c.p - a.p, v = cross(ray, g);
            float det = dot(e, v);
            if (std::abs(det) < 1.e-15f)
                continue;
            V h = origin - a.p, q = cross(h, e);
            float u = dot(h, v) / det, w = dot(ray, q) / det;
            if (!(u >= 0.f && w >= 0.f && u + w <= 1.f))
                continue;
            float t = dot(g, q) / det;
            if (!(t > .00005f && t < limit))
                continue;
            if (hole(world, world.materials.at(f.m & 8191u), a, b, c, u, w))
                continue;
            // The scout only needs the nearest blocker to be closer than
            // the subject, and can exit as soon as it finds one.
            if (!target)
                return true;
            limit = t;
            target->pin.face = f;
            target->pin.index = i;
            target->pin.moving = moving;
            target->pin.u = u;
            target->pin.v = w;
            target->point = interpolate(mesh, f, u, w);
            target->track = -4;
        }
        return false;
    };
    return scan(world.fixed, false) || scan(pose.moving, true);
}
} // namespace

bool Shot::hidden(const World& world, const Pose& pose) const {
    V here = pose.stage.rows[0].xyz, delta = detail(pose.moving) - here;
    float distance = length(delta);
    return intersectDetail(world, pose, here, unit(delta), distance - std::max(.00005f, distance * .00002f),
                           nullptr);
}

V Shot::detail(const Mesh& moving) const {
    if (!pin.moving)
        return point;
    // Face number is in authored order, never in the current BVH order.
    if (pin.index < moving.faces.size()) {
        const auto& face = moving.faces[pin.index];
        const auto& f = pin.face;
        if (face.a == f.a && face.b == f.b && face.c == f.c && face.m == f.m)
            return interpolate(moving, face, pin.u, pin.v);
    }
    throw std::runtime_error("macro lost its moving triangle in shot " + name +
                             ". Use track [X,Y,Z] for changing topology");
}

void Shot::aim(Sample s, Stage& stage, const Stage& drawing, const Mesh& moving, float aspect) const {
    if (track == -4) {
        s.point = detail(moving);
        // Long lens on the original camera. Dolly, focus pulls and framing
        // stay available and the tracker can still drive an off-axis cut.
        stage.rows[0].w *= pin.magnification;
    } else if (drawn && track != -1) {
        s.point = s.subject(drawing);
        s.track = -3;
    }
    s.apply(stage, aspect);
}

void Timeline::pick(Shot& s, const Json& arg, int duration, float aspect) const {
    if (arg.type != Json::List || arg.list.size() < 2 || arg.list.size() > 4)
        throw std::runtime_error("Use macro [x,y] or [x,y,magnification,frame] in the unedited shot");
    const auto& p = arg.list;
    float x = float(p[0].real("macro x", 0., 1.)), y = float(p[1].real("macro y", 0., 1.));
    s.pin.magnification = p.size() > 2 ? float(p[2].real("macro magnification", 1., 32.)) : 3.f;
    const int ref = p.size() > 3 ? p[3].integer("macro frame", 0, duration - 1) : 0;
    Shot raw;
    raw.src = s.src;
    raw.start = s.start;
    raw.speed = s.speed;
    raw.drawn = s.drawn; // a held drawing shows the surface of an earlier frame
    raw.ink = s.ink;
    raw.zoom = raw.light = raw.focus = {1., 1.};
    raw.u = raw.v = {.5, .5};
    std::shared_ptr<std::istream> keep;
    auto world = open(raw, keep);
    Pose pose;
    world.animate(pose, ref / double(fps));
    const auto& r = pose.stage.rows;
    const V origin = r[0].xyz;
    const V ray = unit(r[3].xyz + (r[1].xyz * (x - .5f) + r[2].xyz * ((.5f - y) * aspect)) * (36.f / r[0].w));
    // One ray per explicitly requested detail. A linear pass avoids building
    // either BVH and retains face identity on a cache hit or a trimmed shot.
    intersectDetail(world, pose, origin, ray, 1.e30f, &s);
    if (s.track != -4)
        throw std::runtime_error("macro hit the background. Pick a visible surface in the unedited view");
}
} // namespace forge::film
