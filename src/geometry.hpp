#pragma once
#include "scene.hpp"

namespace forge::geometry {
constexpr V X{1, 0, 0}, Y{0, 1, 0}, Z{0, 0, 1};
inline V tangent(V axis) {
    return std::abs(axis.z) > .999f ? unit(cross(Y, axis)) : unit(cross(Z, axis));
}
// A moving assembly can supply the direction of its zero mark. This keeps
// indexed points on the same side when the axis passes through a pole.
inline V zeroMark(V axis, V zero) {
    return square(zero) > 0 ? unit(zero - axis * dot(zero, axis)) : tangent(axis);
}
inline V polar(V axis, float t, V zero = {}) {
    auto x = zeroMark(axis, zero);
    return x * std::cos(t) + cross(axis, x) * std::sin(t);
}
inline void quad(Mesh& g, V a, V b, V c, V d, u32 material) {
    auto k = u32(g.vertices.size());
    V n = unit(cross(b - a, d - a));
    g.vertices.insert(g.vertices.end(), {{a, n, 0, 0}, {b, n, 1, 0}, {c, n, 1, 1}, {d, n, 0, 1}});
    g.faces.push_back({k, k + 1, k + 2, material});
    g.faces.push_back({k, k + 2, k + 3, material});
}
// The vectors are half extents. Local axes can be rotated independently of the object centre.
inline void block(Mesh& g, V p, V x, V y, V z, u32 m) {
    for (int i = 0; i < 3; i++) {
        quad(g, p - x - y + z, p + x - y + z, p + x + y + z, p - x + y + z, m);
        quad(g, p - x + y - z, p + x + y - z, p + x - y - z, p - x - y - z, m);
        std::swap(x, y);
        std::swap(y, z);
    }
}
inline void box(Mesh& g, V p, V size, u32 m) {
    block(g, p, X * (size.x * .5f), Y * (size.y * .5f), Z * (size.z * .5f), m);
}
inline void rod(Mesh& g, V a, V b, float r, u32 m, int n = 16, float endRadius = -1) {
    V axis = unit(b - a), x = tangent(axis), y = cross(axis, x);
    if (endRadius < 0)
        endRadius = r;
    auto k = u32(g.vertices.size());
    float slope = (r - endRadius) / length(b - a);
    for (int i = 0; i < n; ++i) {
        float t = tau * float(i) / n;
        V rad = x * std::cos(t) + y * std::sin(t), norm = unit(rad + axis * slope);
        g.vertices.push_back({a + rad * r, norm});
        g.vertices.push_back({b + rad * endRadius, norm});
        g.vertices.push_back({a + rad * r, -axis});
        g.vertices.push_back({b + rad * endRadius, axis});
    }
    for (int i = 0; i < n; i++) {
        u32 j = k + i * 4, l = k + ((i + 1) % n) * 4;
        g.faces.push_back({j, l, l + 1, m});
        g.faces.push_back({j, l + 1, j + 1, m});
        if (i && i + 1 < n) {
            g.faces.push_back({k + 2, l + 2, j + 2, m});
            g.faces.push_back({k + 3, j + 3, l + 3, m});
        }
    }
}
inline void sphere(Mesh& g, V p, float radius, u32 m, int n = 24) {
    const auto k = u32(g.vertices.size());
    for (int i = 0; i <= n; ++i) {
        float a = pi * (float(i) / n - .5f);
        for (int j = 0; j < 2 * n; j++) {
            float b = pi * float(j) / n;
            V normal = i == 0   ? -Z
                       : i == n ? Z
                                : V{std::cos(a) * std::cos(b), std::cos(a) * std::sin(b), std::sin(a)};
            g.vertices.push_back({p + normal * radius, normal, float(j) / (2 * n), float(i) / n});
            if (i == n)
                continue;
            u32 row = k + i * 2 * n, here = row + j, next = row + (j + 1) % (2 * n);
            if (i)
                g.faces.push_back({here, next, next + 2 * n, m});
            if (i + 1 < n)
                g.faces.push_back({here, next + 2 * n, here + 2 * n, m});
        }
    }
}
// A turned rectangular profile with four polished 45 degree chamfers.
// Duplicate the vertices at each profile edge, share them along the circumference.
inline void ring(Mesh& g, V p, V axis, float radius, float width, float depth, u32 m, int n = 128,
                 float bevel = .14f, V zero = {}) {
    V x = zeroMark(axis, zero), y = cross(axis, x);
    float b = std::min(width, depth) * bevel, ro = radius + .5f * width, ri = radius - .5f * width,
          z = .5f * depth;
    const float profile[][2] = {{ro - b, -z}, {ro, -z + b}, {ro, z - b},  {ro - b, z},
                                {ri + b, z},  {ri, z - b},  {ri, -z + b}, {ri + b, -z}};
    for (int j = 0; j < 8; ++j) {
        auto& a = profile[j];
        auto& r = profile[(j + 1) % 8];
        float nr = r[1] - a[1], nz = a[0] - r[0];
        if (nr == 0 && nz == 0)
            continue;
        const auto k = u32(g.vertices.size());
        for (int i = 0; i < n; ++i) {
            float t = tau * float(i) / n;
            V rad = x * std::cos(t) + y * std::sin(t);
            V norm = unit(rad * nr + axis * nz);
            g.vertices.push_back({p + rad * a[0] + axis * a[1], norm, float(i) / n, 0});
            g.vertices.push_back({p + rad * r[0] + axis * r[1], norm, float(i) / n, 1});
            u32 s = k + 2 * i, l = k + 2 * ((i + 1) % n);
            g.faces.push_back({s, l, l + 1, m});
            g.faces.push_back({s, l + 1, s + 1, m});
        }
    }
}
inline void ticks(Mesh& g, V c, V axis, float r, float width, float span, float depth, int n, u32 metal,
                  u32 accent, float phase = 0, V zero = {}) {
    for (int i = 0; i < n; ++i) {
        V rad = polar(axis, tau * float(i) / n + phase, zero);
        bool main = i % 5 == 0;
        block(g, c + rad * r, rad * (.5f * span * (main ? 1.8f : 1.f)),
              cross(axis, rad) * (.5f * width * (main ? 1.55f : 1.f)), axis * (depth * .5f),
              main ? accent : metal);
    }
}
struct Random {
    u32 s;
    float next() {
        s = 1664525u * s + 1013904223u;
        return float(s >> 8) / 16777216.f;
    }
    float range(float a, float b) { return a + (b - a) * next(); }
};
} // namespace forge::geometry
