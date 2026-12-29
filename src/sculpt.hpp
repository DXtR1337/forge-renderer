// SPDX-License-Identifier: MIT
// Shapes from distance fields and swept curves, shared by the scenes that are sculpted in code.
#pragma once
#include "geometry.hpp"
#include <functional>
#include <unordered_map>

namespace forge::sculpt {
using namespace geometry;
using Field = std::function<float(V)>;
using Paint = std::function<V(V)>;

inline float clamp01(float a) {
    return std::min(1.f, std::max(0.f, a));
}
inline float ease(float a, float b, float x) {
    float t = clamp01((x - a) / (b - a));
    return t * t * (3.f - 2.f * t);
}
inline V mix(V a, V b, float t) {
    return a * (1.f - t) + b * t;
}
inline V mirror(V p, float side) {
    return {p.x * side, p.y, p.z};
}

// Distance fields. Blends are polynomial, so a cheek runs into a nose.
inline float ball(V p, V c, float r) {
    return length(p - c) - r;
}
inline float egg(V p, V c, V r) {
    V q = p - c, a{q.x / r.x, q.y / r.y, q.z / r.z}, b{a.x / r.x, a.y / r.y, a.z / r.z};
    float k = length(a), g = length(b);
    return g > 1.e-9f ? k * (k - 1.f) / g : -std::min(r.x, std::min(r.y, r.z));
}
inline float cone(V p, V a, V b, float ra, float rb) {
    V d = b - a;
    float t = clamp01(dot(p - a, d) / square(d));
    return length(p - a - d * t) - (ra + (rb - ra) * t);
}
inline float join(float a, float b, float k) {
    float h = std::max(k - std::abs(a - b), 0.f) / k;
    return std::min(a, b) - h * h * k * .25f;
}
inline float carve(float a, float b, float k) {
    return -join(-a, b, k);
}

inline float lattice(int x, int y, int z) {
    u32 h = u32(x) * 374761393u + u32(y) * 668265263u + u32(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffffu) / 16777215.f;
}
inline float wobble(V p) {
    int i = int(std::floor(p.x)), j = int(std::floor(p.y)), k = int(std::floor(p.z));
    float s[3] = {p.x - float(i), p.y - float(j), p.z - float(k)}, sum = 0;
    for (float& a : s)
        a = a * a * (3.f - 2.f * a);
    for (int c = 0; c < 8; ++c) {
        int a = c & 1, b = c >> 1 & 1, d = c >> 2;
        sum += lattice(i + a, j + b, k + d) * (a ? s[0] : 1 - s[0]) * (b ? s[1] : 1 - s[1]) *
               (d ? s[2] : 1 - s[2]);
    }
    return sum * 2.f - 1.f;
}

inline V slope(const Field& f, V p, float e = .0005f) {
    V g{f(p + X * e) - f(p - X * e), f(p + Y * e) - f(p - Y * e), f(p + Z * e) - f(p - Z * e)};
    return square(g) > 1.e-16f ? unit(g) : Z;
}
// Surface nets: one vertex per cell the surface crosses, one quad per crossed
// edge. Blocks that cannot contain the surface are never sampled inside.
inline void skinOver(Mesh& g, const Field& f, V lo, V hi, float cell, u32 material, const Paint& uv) {
    constexpr int B = 8;
    const int nx = int((hi.x - lo.x) / cell) / B + 1, ny = int((hi.y - lo.y) / cell) / B + 1,
              nz = int((hi.z - lo.z) / cell) / B + 1;
    auto key = [](int x, int y, int z) { return u32(x) | u32(y) << 10 | u32(z) << 20; };
    std::unordered_map<u32, u32> made;
    struct Edge {
        int x, y, z, axis;
        bool flip;
    };
    std::vector<Edge> edges;
    float v[B + 1][B + 1][B + 1];
    for (int bz = 0; bz < nz; ++bz)
        for (int by = 0; by < ny; ++by)
            for (int bx = 0; bx < nx; ++bx) {
                V corner = lo + V{float(bx), float(by), float(bz)} * (cell * B);
                if (std::abs(f(corner + V{.5f, .5f, .5f} * (cell * B))) > cell * B * 1.25f)
                    continue;
                for (int k = 0; k <= B; ++k)
                    for (int j = 0; j <= B; ++j)
                        for (int i = 0; i <= B; ++i)
                            v[k][j][i] = f(corner + V{float(i), float(j), float(k)} * cell);
                for (int k = 0; k < B; ++k)
                    for (int j = 0; j < B; ++j)
                        for (int i = 0; i < B; ++i) {
                            V sum{};
                            int hits = 0;
                            auto edge = [&](int a, int b, int c, int d, int e, int h) {
                                float s = v[k + c][j + b][i + a], t = v[k + h][j + e][i + d];
                                if ((s < 0) == (t < 0))
                                    return;
                                float m = s / (s - t);
                                sum = sum +
                                      mix({float(a), float(b), float(c)}, {float(d), float(e), float(h)}, m);
                                ++hits;
                            };
                            for (int a = 0; a < 2; ++a)
                                for (int b = 0; b < 2; ++b)
                                    edge(0, a, b, 1, a, b), edge(a, 0, b, a, 1, b), edge(a, b, 0, a, b, 1);
                            if (!hits)
                                continue;
                            int x = bx * B + i, y = by * B + j, z = bz * B + k;
                            V p = corner + (V{float(i), float(j), float(k)} + sum / float(hits)) * cell;
                            V n = slope(f, p);
                            p = p - n * f(p); // onto the surface, past the grid's own error
                            V chart = uv(p);
                            made[key(x, y, z)] = u32(g.vertices.size());
                            g.vertices.push_back({p, slope(f, p), chart.x, chart.y});
                            const float here = v[k][j][i];
                            const float far[3] = {v[k][j][i + 1], v[k][j + 1][i], v[k + 1][j][i]};
                            for (int a = 0; a < 3; ++a)
                                if ((here < 0) != (far[a] < 0))
                                    edges.push_back({x, y, z, a, here < 0});
                        }
            }
    for (const auto& e : edges) {
        // The two directions across the edge, in cyclic order.
        const int ux = e.axis == 2, uy = e.axis == 0, uz = e.axis == 1;
        const int wx = e.axis == 1, wy = e.axis == 2, wz = e.axis == 0;
        if (e.x < ux + wx || e.y < uy + wy || e.z < uz + wz)
            continue;
        auto p0 = made.find(key(e.x, e.y, e.z)), p1 = made.find(key(e.x - ux, e.y - uy, e.z - uz)),
             p2 = made.find(key(e.x - ux - wx, e.y - uy - wy, e.z - uz - wz)),
             p3 = made.find(key(e.x - wx, e.y - wy, e.z - wz));
        if (p0 == made.end() || p1 == made.end() || p2 == made.end() || p3 == made.end())
            continue;
        u32 q[4] = {p0->second, p1->second, p2->second, p3->second};
        if (!e.flip)
            std::swap(q[1], q[3]);
        g.faces.push_back({q[0], q[1], q[2], material});
        g.faces.push_back({q[0], q[2], q[3], material});
    }
}
// A swept surface p(u, v) with smooth normals. A closed one wraps in u.
inline void sheet(Mesh& g, const std::function<V(float, float)>& p, int nu, int nv, u32 m, bool closed,
                  bool flip = false) {
    const u32 base = u32(g.vertices.size());
    const float e = .0015f;
    for (int j = 0; j <= nv; ++j)
        for (int i = 0; i <= nu; ++i) {
            float u = float(i) / float(nu), v = float(j) / float(nv);
            float a = closed ? u - e : std::max(0.f, u - e), b = closed ? u + e : std::min(1.f, u + e);
            V du = p(b, v) - p(a, v), dv = p(u, std::min(1.f, v + e)) - p(u, std::max(0.f, v - e));
            V n = cross(du, dv);
            n = square(n) > 1.e-20f ? unit(n) : Z;
            g.vertices.push_back({p(u, v), flip ? -n : n, u, v});
        }
    for (int j = 0; j < nv; ++j)
        for (int i = 0; i < nu; ++i) {
            u32 a = base + u32(j * (nu + 1) + i), b = a + 1, c = b + u32(nu) + 1, d = a + u32(nu) + 1;
            if (flip)
                std::swap(b, d);
            g.faces.push_back({a, b, c, m});
            g.faces.push_back({a, c, d, m});
        }
}
// Turn a profile of radius and height around the vertical axis.
inline void turned(Mesh& g, V at, const std::vector<std::pair<float, float>>& profile, u32 m, int n = 64) {
    for (size_t i = 0; i + 1 < profile.size(); ++i) {
        auto a = profile[i], b = profile[i + 1];
        sheet(
            g,
            [=](float u, float v) {
                float r = a.first + (b.first - a.first) * v, t = tau * u;
                return at + V{r * std::cos(t), r * std::sin(t), a.second + (b.second - a.second) * v};
            },
            n, 1, m, true);
    }
}
// A tapered fibre along a curve, three-sided. Shading normals make it round.
inline void fibre(Mesh& g, const std::vector<V>& line, float r, u32 m) {
    const u32 base = u32(g.vertices.size());
    const int n = int(line.size());
    V side = tangent(unit(line[1] - line[0]));
    for (int i = 0; i < n; ++i) {
        V along = unit(line[size_t(std::min(i + 1, n - 1))] - line[size_t(std::max(i - 1, 0))]);
        side = unit(side - along * dot(side, along));
        V up = cross(along, side);
        float t = float(i) / float(n - 1), w = r * (1.f - .60f * t * t);
        for (int j = 0; j < 3; ++j) {
            float a = tau * float(j) / 3.f;
            V d = side * std::cos(a) + up * std::sin(a);
            g.vertices.push_back({line[size_t(i)] + d * w, d, float(j) / 3.f, t});
        }
        if (i == n - 1)
            break;
        for (u32 j = 0; j < 3; ++j) {
            u32 a = base + u32(i) * 3 + j, b = base + u32(i) * 3 + (j + 1) % 3;
            g.faces.push_back({a, b, b + 3, m});
            g.faces.push_back({a, b + 3, a + 3, m});
        }
    }
}
inline void turnMesh(Mesh& g, size_t first, float yaw, float pitch, V move) {
    for (size_t i = first; i < g.vertices.size(); ++i) {
        auto& v = g.vertices[i];
        v.p = rotate(rotate(v.p, X, pitch), Z, yaw) + move;
        v.n = rotate(rotate(v.n, X, pitch), Z, yaw);
    }
}
} // namespace forge::sculpt
