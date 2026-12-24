// SPDX-License-Identifier: MIT
// The Keeper: an old lighthouse keeper, a ship's lantern and heavy rain.
// Everything here is made by code. The head is a distance field turned into a
// mesh, beard and hair are 14,980 tapered fibres, the oilskin and the lantern
// are swept profiles. Units are metres, so skin scatters light at its true scale.
#include "geometry.hpp"
#include <tuple>
#include <unordered_map>

namespace forge {
using namespace geometry;
namespace {
using Field = std::function<float(V)>;
using Paint = std::function<V(V)>;

float clamp01(float a) {
    return std::min(1.f, std::max(0.f, a));
}
float ease(float a, float b, float x) {
    float t = clamp01((x - a) / (b - a));
    return t * t * (3.f - 2.f * t);
}
V mix(V a, V b, float t) {
    return a * (1.f - t) + b * t;
}
V mirror(V p, float side) {
    return {p.x * side, p.y, p.z};
}

// Distance fields. Blends are polynomial, so a cheek runs into a nose.
float ball(V p, V c, float r) {
    return length(p - c) - r;
}
float egg(V p, V c, V r) {
    V q = p - c, a{q.x / r.x, q.y / r.y, q.z / r.z}, b{a.x / r.x, a.y / r.y, a.z / r.z};
    float k = length(a), g = length(b);
    return g > 1.e-9f ? k * (k - 1.f) / g : -std::min(r.x, std::min(r.y, r.z));
}
float cone(V p, V a, V b, float ra, float rb) {
    V d = b - a;
    float t = clamp01(dot(p - a, d) / square(d));
    return length(p - a - d * t) - (ra + (rb - ra) * t);
}
float join(float a, float b, float k) {
    float h = std::max(k - std::abs(a - b), 0.f) / k;
    return std::min(a, b) - h * h * k * .25f;
}
float carve(float a, float b, float k) {
    return -join(-a, b, k);
}

float lattice(int x, int y, int z) {
    u32 h = u32(x) * 374761393u + u32(y) * 668265263u + u32(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffffu) / 16777215.f;
}
float wobble(V p) {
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

V slope(const Field& f, V p, float e = .0005f) {
    V g{f(p + X * e) - f(p - X * e), f(p + Y * e) - f(p - Y * e), f(p + Z * e) - f(p - Z * e)};
    return square(g) > 1.e-16f ? unit(g) : Z;
}
// Surface nets: one vertex per cell the surface crosses, one quad per crossed
// edge. Blocks that cannot contain the surface are never sampled inside.
void skinOver(Mesh& g, const Field& f, V lo, V hi, float cell, u32 material, const Paint& uv) {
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
void sheet(Mesh& g, const std::function<V(float, float)>& p, int nu, int nv, u32 m, bool closed,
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
void turned(Mesh& g, V at, const std::vector<std::pair<float, float>>& profile, u32 m, int n = 64) {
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
void fibre(Mesh& g, const std::vector<V>& line, float r, u32 m) {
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
void turnMesh(Mesh& g, size_t first, float yaw, float pitch, V move) {
    for (size_t i = first; i < g.vertices.size(); ++i) {
        auto& v = g.vertices[i];
        v.p = rotate(rotate(v.p, X, pitch), Z, yaw) + move;
        v.n = rotate(rotate(v.n, X, pitch), Z, yaw);
    }
}

// ---- The head. Origin between the ears, eyes near z = 0, face towards -Y. ----
constexpr V eyeAt{.0315f, -.0735f, .0030f};
constexpr float eyeRadius = .0142f;

float eyelids(V p, float s) {
    V q = mirror(p, s) - eyeAt;
    // A narrow, slightly smiling opening: high lower lid, heavy upper lid.
    float w = clamp01(std::abs(q.x + .001f) / .0145f);
    float middle = -.0008f - .0016f * (q.x / .0145f) + .0012f * w * w;
    float open = std::abs(q.z - middle) - .0056f * std::sqrt(std::max(0.f, 1.f - w * w * w));
    float shell = length(q) - (eyeRadius + .0021f);
    return std::max(shell, -std::max(open * .8f, q.y + .002f));
}
float ear(V p, float s) {
    V q = mirror(p, s) - V{.0800f, .0100f, -.0080f};
    q = rotate(q, Z, -.50f);
    q = rotate(q, X, .16f); // leans back
    // q.x points away from the skull, q.y back, q.z up.
    float a = std::atan2(q.z / .036f, q.y / .023f);
    V rim{.0085f + .0030f * std::sin(a), .0225f * std::cos(a), .0350f * std::sin(a)};
    if (rim.z < 0)
        rim.y *= 1.f + .55f * rim.z / .035f;
    float helix = length(q - rim) - (.0046f - .0010f * ease(.4f, -.9f, std::sin(a)));
    float blade = egg(q, {.0030f, -.0010f, .0010f}, {.0050f, .0215f, .0335f});
    float bowl = egg(q, {.0090f, -.0040f, -.0020f}, {.0075f, .0110f, .0150f});
    float fold = cone(q, {.0075f, .0110f, .0170f}, {.0070f, .0105f, -.0130f}, .0035f, .0032f);
    float d = join(blade, helix, .004f);
    d = join(d, fold, .004f);
    d = carve(d, bowl, .005f);
    d = join(d, egg(q, {.0050f, -.0060f, -.0330f}, {.0055f, .0090f, .0110f}), .008f);
    d = join(d, ball(q, {.0050f, -.0150f, -.0040f}, .0050f), .006f);
    return join(d, cone(q, {-.0100f, -.0060f, .0060f}, {.0010f, -.0040f, -.0040f}, .0140f, .0100f), .008f);
}
float head(V p) {
    float d = egg(p, {0, .012f, .042f}, {.077f, .096f, .088f});
    d = join(d, egg(p, {0, -.018f, -.046f}, {.063f, .072f, .078f}), .040f);
    d = join(d, cone(p, {0, .020f, -.080f}, {0, .036f, -.230f}, .056f, .062f), .030f);
    const float s = p.x < 0 ? -1.f : 1.f;
    V m = mirror(p, s); // both halves share one side
    d = join(d, egg(m, {.0440f, -.0560f, -.0230f}, {.0270f, .0230f, .0190f}), .022f); // cheekbone
    d = join(d, ball(m, {.0370f, -.0700f, -.0400f}, .0190f), .022f);
    d = join(d, cone(m, {.0120f, -.0900f, .0250f}, {.0500f, -.0680f, .0230f}, .0115f, .0090f), .016f); // brow
    d = carve(d, egg(m, {.0320f, -.0960f, .0030f}, {.0200f, .0170f, .0125f}), .014f); // socket
    // A weathered, generous nose.
    float nose = cone(p, {.0010f, -.0880f, .0180f}, {.0030f, -.1180f, -.0240f}, .0085f, .0135f);
    nose = join(nose, egg(p, {.0030f, -.1245f, -.0350f}, {.0205f, .0190f, .0180f}), .012f);
    nose = join(nose, egg(m, {.0185f, -.1080f, -.0400f}, {.0105f, .0140f, .0105f}), .009f);
    nose = carve(nose, egg(m, {.0098f, -.1160f, -.0520f}, {.0052f, .0085f, .0060f}), .005f);
    nose =
        carve(nose, cone(m, {.0215f, -.1180f, -.0300f}, {.0245f, -.1020f, -.0300f}, .0020f, .0020f), .007f);
    d = join(d, nose, .014f);
    d = carve(d, cone(m, {.0260f, -.1000f, -.0380f}, {.0440f, -.0760f, -.0820f}, .0004f, .0040f),
              .008f); // laugh line
    // Bags and lids, then the small creases an outdoor life leaves.
    d = join(d, cone(m, {.0190f, -.0850f, -.0125f}, {.0450f, -.0755f, -.0110f}, .0052f, .0040f), .007f);
    d = join(d, eyelids(p, s), .0045f);
    for (int i = 0; i < 3; ++i) {
        float a = float(i) - 1.f;
        V from{.0490f, -.0735f, .0020f + .0030f * a}, to{.0640f, -.0560f, .0025f + .0100f * a};
        d = carve(d, cone(m, from, to, .0010f, .0006f), .0032f);
    }
    d = carve(d, cone(m, {.0050f, -.1010f, .0150f}, {.0065f, -.0980f, .0300f}, .0010f, .0008f), .0040f);
    d = join(d, egg(p, {0, -.0880f, -.0840f}, {.0230f, .0110f, .0062f}), .008f); // lower lip
    d = join(d, ear(p, s), .006f);
    // Uneven, slightly pitted surface. The shader adds the pores.
    d += .00055f * wobble(p * 95.f) + .00030f * wobble(p * 230.f);
    return d;
}
V headChart(V p) {
    return {std::atan2(p.x, -p.y) / tau + .5f, (p.z + .26f) / .40f, 0};
}

std::vector<u8> encode(int size, const std::function<V(float, float)>& f) {
    std::vector<u8> image(size_t(size) * size_t(size) * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            V c = f((float(x) + .5f) / float(size), (float(y) + .5f) / float(size));
            u8* out = &image[(size_t(y) * size_t(size) + size_t(x)) * 4];
            for (int k = 0; k < 3; ++k)
                out[k] = u8(255.f * std::pow(clamp01(c[k]), 1.f / 2.2f) + .5f);
            out[3] = 255;
        }
    return image;
}
V complexion(float u, float v) {
    float a = (u - .5f) * tau, z = v * .40f - .26f, x = std::abs(a);
    auto spot = [&](float ca, float cz, float ra, float rz) {
        float p = (x - ca) / ra, q = (z - cz) / rz;
        return std::exp(-p * p - q * q);
    };
    V c{.640f, .405f, .290f};
    float veins = .5f + .5f * wobble({u * 90.f, v * 60.f, 3.1f}), patches = wobble({u * 22.f, v * 16.f, 8.f});
    float red = 1.05f * spot(.0f, -.034f, .20f, .020f) + .85f * spot(.62f, -.034f, .30f, .022f) +
                .75f * spot(1.62f, -.010f, .42f, .036f) + .35f * spot(.40f, -.012f, .22f, .008f);
    c = mix(c, {.600f, .235f, .165f}, clamp01(red * (.62f + .38f * veins)));
    c = c * (1.f + .09f * patches);
    // Sun spots on the temples and the bridge of the nose.
    float spots = ease(.42f, .66f, wobble({u * 130.f, v * 84.f, 21.f})) * (.5f + .5f * patches);
    c = mix(c, {.330f, .165f, .095f}, .50f * spots * ease(-.055f, .0f, z));
    return c;
}
// Pores, fine lines and the deeper ones an outdoor life leaves, as a normal map
// over the same chart. Heights in metres, stamped, then differentiated.
std::vector<u8> relief(int size, float strength) {
    std::vector<float> h(size_t(size) * size_t(size));
    const float du = tau * .088f / float(size), dv = .40f / float(size);
    auto stamp = [&](float u, float v, float r, float depth) {
        const int cx = int(u * float(size)), cy = int(v * float(size)), nx = int(2.2f * r / du) + 1,
                  ny = int(2.2f * r / dv) + 1;
        for (int y = std::max(0, cy - ny); y <= std::min(size - 1, cy + ny); ++y)
            for (int x = std::max(0, cx - nx); x <= std::min(size - 1, cx + nx); ++x) {
                float a = (float(x) - u * float(size)) * du / r, b = (float(y) - v * float(size)) * dv / r;
                h[size_t(y) * size_t(size) + size_t(x)] -= depth * std::exp(-a * a - b * b);
            }
    };
    Random rnd{611};
    for (int i = 0; i < 210000; ++i) {
        float depth = rnd.range(.00001f, .00006f), r = rnd.range(.00016f, .00034f);
        float v = rnd.next(), u = rnd.next();
        stamp(u, v, r, depth);
    }
    auto line = [&](float a0, float z0, float a1, float z1, float sag, float r, float depth) {
        for (float s : {-1.f, 1.f}) {
            const float shift = rnd.range(-.002f, .002f), seed = rnd.range(0, 90);
            for (int i = 0; i <= 260; ++i) {
                float k = float(i) / 260.f, a = a0 + (a1 - a0) * k;
                float z =
                    z0 + (z1 - z0) * k + sag * std::sin(pi * k) + shift + .0011f * wobble({k * 7.f, seed, s});
                float fade =
                    ease(0, .16f, k) * ease(1.f, .72f, k) * (.75f + .25f * wobble({k * 12.f, seed, 4.f}));
                stamp(.5f + s * a / tau, (z + .26f) / .40f, r, depth * fade * .22f);
            }
        }
    };
    for (int i = 0; i < 5; ++i)
        line(-.05f, .040f + .0085f * float(i), .85f, .036f + .0088f * float(i), .0035f, .0008f,
             .00055f); // forehead
    for (int i = 0; i < 9; ++i)
        line(.70f, .004f - .001f * float(i), 1.15f, .020f - .0052f * float(i), -.002f, .0005f,
             .00036f); // crow's feet
    for (int i = 0; i < 7; ++i)
        line(.22f, -.0115f - .0020f * float(i), .72f, -.0125f - .0024f * float(i), -.0045f, .0004f,
             .00026f); // under the eye
    for (int i = 0; i < 6; ++i)
        line(.38f + .07f * float(i), -.030f, .55f + .10f * float(i), -.072f, .002f, .0007f, .00034f); // cheek
    for (int i = 0; i < 4; ++i)
        line(.02f + .02f * float(i), .012f, .03f + .025f * float(i), .036f, 0, .0006f, .00018f);
    std::vector<u8> image(h.size() * 4);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            auto at = [&](int a, int b) {
                return h[size_t(std::min(size - 1, std::max(0, b))) * size_t(size) +
                         size_t((a + size) % size)];
            };
            float a = -(at(x + 1, y) - at(x - 1, y)) / (2 * du * strength),
                  b = -(at(x, y + 1) - at(x, y - 1)) / (2 * dv * strength);
            u8* out = &image[(size_t(y) * size_t(size) + size_t(x)) * 4];
            out[0] = u8(127.5f + 127.5f * std::max(-1.f, std::min(1.f, a)));
            out[1] = u8(127.5f + 127.5f * std::max(-1.f, std::min(1.f, b)));
            out[2] = out[3] = 255;
        }
    return image;
}
V iris(float u, float v) {
    // The pole of the sphere looks out of the head: v runs from it to the back.
    float r = v * pi, a = u * tau;
    V white = mix({.72f, .66f, .60f}, {.62f, .30f, .24f},
                  ease(.75f, 1.5f, r) + .12f * std::abs(wobble({a * 6.f, r * 5.f, 1.f})));
    if (r > .50f)
        return white;
    float ray = .5f + .5f * wobble({std::cos(a) * 9.f, std::sin(a) * 9.f, r * 5.f});
    V blue = mix({.050f, .150f, .200f}, {.230f, .420f, .440f}, ray * ease(.16f, .40f, r));
    blue = mix(blue, {.42f, .27f, .10f}, .55f * ease(.29f, .19f, r));
    blue = blue * (1.f - .85f * ease(.40f, .47f, r));
    blue = mix(blue, white, ease(.465f, .50f, r));
    return mix({.004f, .004f, .005f}, blue, ease(.170f, .190f, r));
}

struct Palette {
    u32 skin, eye, wet, core, hair[3], oil, thread, dark, cloth, brass, bright, steel, glass, lens, drop,
        wood, stone, sea, flame, mantle, lamp[5], window;
};

void growBeard(Mesh& g, const Palette& m, const Field& face) {
    Random rnd{41};
    auto root = [&](V from, V to) { // march onto the skin
        V d = unit(to - from), p = from;
        for (int i = 0; i < 60; ++i) {
            float s = face(p);
            if (s < .0002f || p.y > .3f)
                break;
            p = p + d * (s * .8f);
        }
        return p;
    };
    auto strand = [&](V p, V first, V middle, V last, float size, float r, float curl, int steps) {
        std::vector<V> line{p - first * .0015f};
        float turn = rnd.range(0, tau), k = rnd.range(.8f, 1.25f);
        V side = tangent(unit(first)), up = cross(unit(first), side), at = p;
        for (int i = 1; i <= steps; ++i) {
            float t = float(i) / float(steps);
            V d = unit(mix(mix(first, middle, ease(0, .45f, t)), last, ease(.35f, 1.f, t)));
            at = at + d * (size / float(steps));
            float s = face(at);
            if (s < .0012f)
                at = at + slope(face, at) * (.0012f - s);
            float w = turn + t * 5.2f * k;
            line.push_back(at + (side * std::cos(w) + up * std::sin(w)) * (curl * t));
        }
        fibre(g, line, r, m.hair[int(rnd.range(0, 2.999f))]);
    };
    // Beard: a full round one, in locks. Strands lean towards the tip of theirs.
    for (int lock = 0; lock < 560; ++lock) {
        float a = rnd.range(-1.62f, 1.62f), low = std::abs(a) / 1.62f;
        float z = rnd.range(-.150f, -.066f + .066f * std::pow(low, 1.6f));
        if (std::abs(a) < .30f && z > -.092f)
            z -= .030f; // the lower lip stays clear
        V n{std::sin(a), -std::cos(a), 0};
        V fall = unit(V{.26f * std::sin(a), -.56f + .44f * low, -.95f});
        fall = unit(fall + V{rnd.range(-.22f, .22f), rnd.range(-.18f, .18f), rnd.range(-.12f, .12f)});
        V hook = unit(fall + V{rnd.range(-.45f, .45f), rnd.range(-.10f, .40f), rnd.range(-.1f, .3f)});
        float size = rnd.range(.052f, .086f) * (1.f - .45f * low) * (1.f + .22f * ease(-.07f, -.14f, z));
        for (int i = 0; i < 13; ++i) {
            float b = a + rnd.range(-.060f, .060f), h = z + rnd.range(-.0060f, .0060f);
            V out{std::sin(b), -std::cos(b), 0};
            V p = root(V{0, -.010f, h} + out * .16f, {0, -.004f, h});
            V gather = (n - out) * 1.1f + V{rnd.range(-.08f, .08f), rnd.range(-.08f, .08f), 0};
            float curl = rnd.range(.0004f, .0026f), thick = rnd.range(.00040f, .00064f);
            strand(p, unit(out * .95f - Z * .55f), unit(fall + gather), unit(hook + gather),
                   size * rnd.range(.72f, 1.10f), thick, curl, 9);
        }
    }
    // Moustache: it starts under the nose, runs out over the lip and lifts at the ends.
    for (int lock = 0; lock < 300; ++lock) {
        float s = lock & 1 ? 1.f : -1.f, x = .0015f + .036f * std::pow(rnd.next(), 1.25f), t = x / .0375f;
        float top = -.0510f - .012f * t * t, z = top - rnd.next() * (.0170f - .004f * t);
        V flow{s * (.52f + .75f * t), -.42f + .48f * t, -.62f + .22f * t};
        flow = flow + V{rnd.range(-.16f, .16f), rnd.range(-.12f, .12f), rnd.range(-.16f, .16f)};
        V tip{s * 1.f, .22f + .30f * t, rnd.range(-.45f, .30f) + .20f * t};
        float size = rnd.range(.024f, .046f) * (1.f - .25f * t);
        for (int i = 0; i < 12; ++i) {
            float q = std::max(.0004f, x + rnd.range(-.0024f, .0024f)), h = z + rnd.range(-.0022f, .0022f);
            V p = root({s * q, -.17f, h}, {s * q * .7f, 0, h});
            V loose{rnd.range(-.10f, .10f), rnd.range(-.10f, .10f), rnd.range(-.10f, .10f)};
            float curl = rnd.range(.0002f, .0014f), thick = rnd.range(.00036f, .00056f);
            strand(p, unit(V{s * (.15f + .6f * t), -1.f, -.25f}), unit(flow + loose),
                   unit(tip + loose * 1.6f), size * rnd.range(.65f, 1.15f), thick, curl, 8);
        }
    }
    // Brows: bushy, combed outwards, a few rebels.
    for (int i = 0; i < 1500; ++i) {
        float s = i & 1 ? 1.f : -1.f, x = .0085f + .0490f * std::pow(rnd.next(), 1.15f),
              t = (x - .0085f) / .049f;
        float body = std::sin(pi * std::min(1.f, .16f + .84f * t)) * .7f + .3f;
        float z = .0205f + .0100f * std::sin(t * 2.3f) - .0100f * t * t + rnd.range(-.0062f, .0062f) * body;
        V p = root({s * x * 1.25f, -.17f, z}, {s * x * .75f, 0, z});
        bool rebel = rnd.next() < .10f;
        V first = unit({s * (.25f + .7f * t), -1.f, .55f + rnd.range(-.35f, .45f)});
        V flow = unit({s * 1.1f, -.42f + .5f * t, .18f - .50f * t + rnd.range(-.35f, .35f)});
        V last =
            unit({s * 1.2f, .05f + .4f * t, -.55f - .35f * t + rnd.range(-.3f, .3f) + (rebel ? 1.1f : 0.f)});
        float curl = rnd.range(.0002f, .0010f), thick = rnd.range(.00030f, .00046f);
        strand(p, first, flow, last, rnd.range(.009f, .019f) * (rebel ? 1.35f : 1.f), thick, curl, 7);
    }
    // Sideburns and the hair under the hat.
    for (int i = 0; i < 2600; ++i) {
        float s = i & 1 ? 1.f : -1.f, a = rnd.range(1.02f, 1.36f), z = rnd.range(-.030f, .062f);
        if (i % 3 == 0)
            a = rnd.range(1.95f, 2.9f), z = rnd.range(-.10f, .05f);
        V out{s * std::sin(a), -std::cos(a), 0};
        V p = root(V{0, .012f, z} + out * .16f, {0, .012f, z});
        V hang = unit(V{s * .22f, .16f, -1.f});
        float curl = rnd.range(.0005f, .0022f), thick = rnd.range(.00028f, .00044f);
        strand(p, unit(out * .8f - Z * .7f), hang, hang, rnd.range(.022f, .046f), thick, curl, 6);
    }
}

// The sou'wester: a dome of six panels, a short brim in front, a long one behind.
V hatPoint(float u, float t, float lift) {
    float a = tau * u, back = .5f - .5f * std::cos(a); // 0 in front, 1 behind
    float s = std::sin(a), c = -std::cos(a);
    float r, z;
    if (t < .60f) {
        float k = t / .60f, w = k * pi * .5f;
        r = std::sin(w);
        z = .112f * std::pow(std::max(0.f, std::cos(w)), .80f);
        float seam = std::abs(std::remainder(a + pi / 6.f, pi / 3.f));
        r *= 1.f + .026f * ease(.0f, .24f, seam) * std::sin(w * 2.f) +
             .012f * ease(.05f, .0f, seam) * std::sin(w);
    } else {
        float k = (t - .60f) / .40f, reach = .46f + .62f * std::pow(back, 1.4f);
        r = 1.f + reach * k;
        z = -.010f * k + (.022f * (1.f - back) - .066f * back) * std::pow(k, 1.5f) * (1.f + .4f * k) -
            .020f * s * s * k;
    }
    V p{r * s * .0920f, .014f + r * c * .1080f, .036f + z + .012f * back * -1.f};
    float fold = wobble(p * 21.f) * .0032f + wobble(p * 55.f) * .0009f;
    p.z += fold * (.8f + .9f * ease(.40f, .70f, t));
    p = p * (1.f + lift);
    return p;
}
void dress(World& w, const Palette& m) {
    Mesh& g = w.fixed;
    const size_t start = g.vertices.size();
    const Field face = head;
    skinOver(g, face, {-.115f, -.150f, -.175f}, {.115f, .125f, .145f}, .00105f, m.skin, headChart);
    for (float s : {-1.f, 1.f}) {
        // Both eyes meet a little to the side of the lens.
        V at = mirror(eyeAt, s), look = unit(V{s > 0 ? .425f : .405f, -1.f, .020f});
        V x = tangent(look), y = cross(look, x);
        sheet(
            g,
            [=](float u, float v) {
                float a = tau * u, r = pi * v, bulge = eyeRadius + .0011f * ease(.62f, .20f, r);
                return at + (look * std::cos(r) + (x * std::cos(a) + y * std::sin(a)) * std::sin(r)) * bulge;
            },
            48, 48, m.eye, true, true);
        // The wet line along the lower lid catches the lantern.
        std::vector<V> tear;
        for (int i = 0; i <= 10; ++i) {
            float q = -.0115f + .0023f * float(i), wq = q / .0145f;
            float z = -.0008f - .0016f * wq - .0050f * std::sqrt(std::max(0.f, 1.f - std::abs(wq * wq * wq)));
            float y0 = -std::sqrt(std::max(0.f, eyeRadius * eyeRadius * 1.02f - q * q - z * z));
            tear.push_back(mirror(eyeAt + V{q, y0 - .0002f, z}, s));
        }
        fibre(g, tear, .0006f, m.wet);
    }
    growBeard(g, m, face);
    skinOver(
        g,
        [&](V p) {
            float d = egg(p, {0, -.056f, -.128f}, {.058f, .040f, .056f});
            return join(d, egg(p, {0, -.030f, -.095f}, {.068f, .052f, .036f}), .03f) +
                   .002f * wobble(p * 60.f);
        },
        {-.1f, -.13f, -.22f}, {.1f, .06f, -.03f}, .003f, m.core, headChart);
    // Round spectacles, low on the nose.
    for (float s : {-1.f, 1.f}) {
        V c{s * .0325f + .0015f, -.1105f, -.0050f}, axis = unit({s * .16f, -1.f, .12f});
        ring(g, c, axis, .0225f, .0022f, .0026f, m.bright, 72, .3f);
        V x = tangent(axis), y = cross(axis, x);
        sheet(
            g,
            [=](float u, float v) {
                float a = tau * u, r = .0216f * v;
                return c + (x * std::cos(a) + y * std::sin(a)) * r + axis * (.0022f * (1.f - v * v));
            },
            48, 10, m.lens, true, true);
        V hinge = c + X * (s * .0222f) + Z * .004f + Y * .003f;
        rod(g, hinge, {s * .0790f, -.030f, .004f}, .0010f, m.bright, 10);
        rod(g, {s * .0790f, -.030f, .004f}, {s * .0850f, .014f, .008f}, .0010f, m.bright, 10);
        sphere(g, hinge, .0017f, m.bright, 8);
    }
    std::vector<V> bridge;
    for (int i = 0; i <= 8; ++i) {
        float a = pi * float(i) / 8.f;
        bridge.push_back(
            {.0015f - .0105f * std::cos(a), -.1118f - .0040f * std::sin(a), -.0030f + .0050f * std::sin(a)});
    }
    fibre(g, bridge, .0013f, m.bright);
    // Hat, outside and lining, a rolled edge and a band.
    sheet(g, [](float u, float v) { return hatPoint(u, v, 0); }, 200, 90, m.oil, true, true);
    sheet(g, [](float u, float v) { return hatPoint(u, v, -.022f); }, 120, 60, m.dark, true);
    std::vector<V> edge;
    for (int i = 0; i <= 160; ++i)
        edge.push_back(mix(hatPoint(float(i) / 160.f, 1.f, 0), hatPoint(float(i) / 160.f, 1.f, -.022f), .5f));
    for (size_t i = 0; i + 1 < edge.size(); ++i)
        rod(g, edge[i], edge[i + 1], .0021f, m.oil, 8);
    // Stitched rows on the brim, a double seam where the crown meets it.
    auto stitches = [&](float t, int count) {
        for (int i = 0; i < count; ++i) {
            float u = float(i) / float(count), e = .31f / float(count);
            V a = hatPoint(u, t, 0), b = hatPoint(u + e, t, 0), c = hatPoint(u, t + .004f, 0);
            V n = unit(cross(b - a, c - a));
            if (n.z < 0)
                n = -n;
            rod(g, a + n * .0001f, b + n * .0001f, .00042f, m.thread, 5);
        }
    };
    for (float t : {.585f, .625f, .70f, .775f, .85f, .925f})
        stitches(t, t < .63f ? 170 : 230);
    // Rain that has not run off yet: beads on the crown, drops along the edge.
    Random rnd{977};
    for (int i = 0; i < 1100; ++i) {
        float u = rnd.next(), t = rnd.range(.10f, .985f), e = .004f;
        V p = hatPoint(u, t, 0), du = hatPoint(u + e, t, 0) - hatPoint(u - e, t, 0),
          dv = hatPoint(u, t + e, 0) - hatPoint(u, t - e, 0), n = unit(cross(dv, du));
        if (n.z < 0)
            n = -n;
        float r = .00045f + .0013f * std::pow(rnd.next(), 4.f);
        sphere(g, p + n * (r * .1f), r, m.drop, 6);
    }
    for (int i = 0; i < 46; ++i) {
        V p = edge[size_t(rnd.range(0, 159.9f))];
        float r = rnd.range(.0009f, .0021f);
        sphere(g, p - Z * (.0021f + r * .5f), r, m.drop, 8);
    }
    turnMesh(g, start, -.40f, .05f, {});
}
void coat(Mesh& g, const Palette& m) {
    // Jersey: a rolled, ribbed collar under the beard.
    sheet(
        g,
        [](float u, float v) {
            float a = tau * u, k = v * pi * 1.6f - .6f;
            float r = .076f + .012f * std::sin(k) + .0022f * std::sin(a * 46.f) + .010f * v;
            return V{r * std::cos(a), .026f + r * 1.02f * std::sin(a),
                     -.128f - .080f * v + .010f * std::cos(k)};
        },
        420, 30, m.cloth, true, true);
    // Oilskin: shoulders, arms and stiff folds that run out from the neck.
    auto shoulders = [](V p) {
        float d = egg(p, {.010f, .055f, -.420f}, {.225f, .140f, .225f});
        const V fold{std::atan2(p.x - .01f, -.16f - p.z) * 5.2f, length(p - V{0, .04f, -.16f}) * 9.f,
                     p.y * 12.f};
        float ridge = 1.f - std::abs(wobble(fold)), small = 1.f - std::abs(wobble(fold * 2.3f + X * 9.f));
        for (float s : {-1.f, 1.f}) {
            float arm =
                cone(p, {s * .205f + .01f, .052f, -.365f}, {s * .262f + .01f, .005f, -.68f}, .083f, .074f);
            d = join(d, arm, .035f);
        }
        d -= .0075f * ridge * ridge * ridge + .0028f * small * small * small;
        return d + .0012f * wobble(p * 41.f);
    };
    skinOver(g, shoulders, {-.36f, -.16f, -.62f}, {.38f, .24f, -.16f}, .0030f, m.oil,
             [](V p) { return V{p.x * 4.f, p.z * 4.f, 0}; });
    auto front = [&](float x, float z, float lift) { // the coat's surface, seen from the camera
        V p{x, -.30f, z};
        for (int i = 0; i < 90; ++i) {
            float s = shoulders(p);
            if (s < .0002f || p.y > .3f)
                break;
            p.y += s * .75f;
        }
        return p + slope(shoulders, p, .003f) * lift;
    };
    // The placket: a doubled strip down the front with two rows of stitches.
    auto strip = [&](float u, float v) {
        float edge = std::pow(std::abs(2.f * u - 1.f), 10.f);
        return front(-.012f + .062f * u + .010f * v, -.235f - .36f * v, .0062f - .0070f * edge);
    };
    sheet(g, strip, 26, 90, m.oil, false, true);
    auto sew = [&](V a, V b, int count) {
        for (int i = 0; i < count; ++i) {
            V p = mix(a, b, float(i) / float(count)), q = mix(a, b, (float(i) + .58f) / float(count));
            rod(g, front(p.x, p.z, .0002f), front(q.x, q.z, .0002f), .00055f, m.thread, 5);
        }
    };
    for (float u : {.10f, .90f})
        for (int i = 0; i < 96; ++i)
            rod(g, strip(u, float(i) / 96.f) + Y * -.0002f, strip(u, (float(i) + .58f) / 96.f) + Y * -.0002f,
                .00055f, m.thread, 5);
    for (float v : {.17f, .44f, .71f}) {
        V c = strip(.5f, v),
          n = unit(cross(strip(.5f, v + .01f) - strip(.5f, v - .01f), strip(.6f, v) - strip(.4f, v)));
        if (n.y > 0)
            n = -n;
        rod(g, c, c + n * .0032f, .0098f, m.brass, 48);
        ring(g, c + n * .0034f, n, .0090f, .0022f, .0022f, m.bright, 48, .3f);
        sphere(g, c + n * .0030f, .0036f, m.bright, 16);
    }
    for (float s : {-1.f, 1.f}) { // raglan seams
        V a{s * .088f + .01f, 0, -.262f}, b{s * .172f + .01f, 0, -.47f};
        std::vector<V> seam;
        for (int i = 0; i <= 40; ++i) {
            V p = mix(a, b, float(i) / 40.f);
            seam.push_back(front(p.x, p.z, .0004f));
        }
        for (size_t i = 0; i + 1 < seam.size(); ++i)
            rod(g, seam[i], seam[i + 1], .0013f, m.oil, 8);
        sew(a + X * (s * .0055f), b + X * (s * .0055f), 62);
        sew(a - X * (s * .0055f), b - X * (s * .0055f), 62);
    }
    // A stiff collar, open under the beard.
    auto collar = [](float u, float v, float grow) {
        float a = pi * .5f + pi * (2.f * u - 1.f) * .93f, end = std::pow(std::abs(2.f * u - 1.f), 4.f);
        float r = .094f + .026f * v + .012f * end * v + grow;
        V p{.004f + r * 1.10f * std::cos(a), .036f + r * std::sin(a),
            -.262f + v * (.128f - .046f * end) - .010f * end};
        return p + V{1, .6f, .5f} * (.0040f * wobble(p * 22.f)) + V{0, -.010f, 0} * (end * (1.f - v));
    };
    sheet(g, [=](float u, float v) { return collar(u, v, 0); }, 170, 36, m.oil, false, true);
    sheet(g, [=](float u, float v) { return collar(u, v, -.0036f); }, 170, 36, m.dark, false);
    auto rim = [&](float u, float v) { return mix(collar(u, v, 0), collar(u, v, -.0036f), .5f); };
    for (int i = 0; i < 170; ++i) {
        rod(g, rim(float(i) / 170.f, 1), rim(float(i + 1) / 170.f, 1), .0025f, m.oil, 8);
        for (float v : {.90f, .10f})
            rod(g, collar(float(i) / 170.f, v, .0002f), collar((float(i) + .58f) / 170.f, v, .0002f), .00055f,
                m.thread, 5);
    }
    for (int i = 0; i < 30; ++i)
        for (float u : {0.f, 1.f})
            rod(g, rim(u, float(i) / 30.f), rim(u, float(i + 1) / 30.f), .0025f, m.oil, 8);
    Random rnd{3};
    for (int i = 0; i < 1500; ++i) {
        V p{rnd.range(-.32f, .34f), rnd.range(-.12f, .12f), -.12f};
        if (i & 1) {
            float z = rnd.range(-.42f, -.24f);
            p = front(rnd.range(-.30f, .32f), z, 0);
        } else
            for (int k = 0; k < 60; ++k)
                p.z -= std::max(.0002f, shoulders(p) * .75f);
        if (p.z < -.5f || p.y > .2f)
            continue;
        float r = .0005f + .0016f * std::pow(rnd.next(), 4.f);
        sphere(g, p, r, m.drop, 6);
    }
}

// ---- A ship's lantern. Origin at the flame. ----
constexpr V lanternAt{-.300f, -.105f, -.070f};
void lantern(Mesh& g, const Palette& m, V at) {
    turned(g, at,
           {{.0f, -.098f},
            {.050f, -.098f},
            {.054f, -.094f},
            {.054f, -.088f},
            {.049f, -.084f},
            {.049f, -.062f},
            {.052f, -.058f},
            {.052f, -.052f},
            {.040f, -.044f},
            {.020f, -.040f},
            {.017f, -.030f},
            {.012f, -.026f},
            {.0f, -.025f}},
           m.brass, 96);
    turned(g, at,
           {{.049f, .058f},
            {.053f, .062f},
            {.053f, .068f},
            {.046f, .074f},
            {.042f, .092f},
            {.034f, .096f},
            {.034f, .104f},
            {.040f, .108f},
            {.024f, .122f},
            {.010f, .127f},
            {.0f, .128f}},
           m.brass, 96);
    turned(g, at, {{.0f, .057f}, {.049f, .058f}}, m.brass, 96);
    ring(g, at + Z * -.073f, Z, .0495f, .003f, .003f, m.bright, 96, .3f);
    ring(g, at + Z * .083f, Z, .0445f, .003f, .003f, m.bright, 96, .3f);
    // The globe bellies out between its two seats. Only the half towards the
    // camera is there: the other one would mirror the flame, blown up behind it.
    sheet(
        g,
        [=](float u, float v) {
            float a = pi * (1.f + u), r = .0385f + .0095f * std::sin(pi * v);
            return at + V{r * std::cos(a), r * std::sin(a), -.046f + .104f * v};
        },
        36, 24, m.glass, false);
    for (int i = 0; i < 6; ++i) {
        float a = tau * (float(i) + .25f) / 6.f;
        V d{std::cos(a), std::sin(a), 0};
        rod(g, at + d * .0505f - Z * .056f, at + d * .0505f + Z * .062f, .0019f, m.brass, 12);
        sphere(g, at + d * .0505f + Z * .066f, .0032f, m.bright, 8);
    }
    for (float z : {-.018f, .026f})
        ring(g, at + Z * z, Z, .0505f, .0022f, .0022f, m.brass, 96, .3f);
    // Vents in the chimney, wick tube, flame.
    for (int i = 0; i < 14; ++i) {
        float a = tau * float(i) / 14.f;
        V d{std::cos(a), std::sin(a), 0};
        block(g, at + d * .0440f + Z * .0835f, cross(Z, d) * .0030f, d * .0014f, Z * .0050f, m.dark);
    }
    rod(g, at - Z * .028f, at - Z * .014f, .0058f, m.bright, 24);
    sheet(
        g,
        [=](float u, float v) {
            float a = tau * u, r = .0092f * std::pow(std::max(0.f, std::sin(pi * std::pow(v, .52f))), .85f) *
                                   (1.f - .35f * v);
            return at + V{r * std::cos(a) + .0012f * v * v, r * std::sin(a), -.0150f + .0440f * v};
        },
        32, 40, m.flame, true);
    // Its glow: a picture on a card that adds light and hides nothing.
    const u32 card = u32(g.vertices.size());
    for (int i = 0; i < 4; ++i) {
        float u = i & 1 ? 1.f : 0.f, v = i & 2 ? 1.f : 0.f;
        g.vertices.push_back({at + V{.064f * (u - .5f), -.012f, .104f * v - .043f}, -Y, u, v});
    }
    g.faces.push_back({card, card + 1, card + 3, m.mantle});
    g.faces.push_back({card, card + 3, card + 2, m.mantle});
    // Handle and chain.
    for (int i = 0; i < 22; ++i) {
        auto arc = [&](int k) {
            float a = pi * float(k) / 22.f;
            return at + V{.056f * std::cos(a), 0, .064f + .102f * std::sin(a)};
        };
        rod(g, arc(i), arc(i + 1), .0020f, m.steel, 10);
    }
    for (int i = 0; i < 26; ++i)
        ring(g, at + Z * (.176f + .0165f * float(i)), i & 1 ? X : Y, .0080f, .0026f, .0026f, m.steel, 20,
             .3f);
}
} // namespace

World keeper() {
    World w;
    Palette m{};
    w.textures[3].push_back(encode(1024, complexion));
    w.textures[1].push_back(encode(256, iris));
    m.skin = w.material({1, 1, 1}, 0, .5f, 4);
    w.textures[4].push_back(relief(2048, .6f));
    w.materials[m.skin].maps[0] = 3 * 4096;
    w.materials[m.skin].maps[2] = 4 * 4096;
    w.materials[m.skin].normalScale = .6f;
    m.eye = w.material({1, 1, 1}, 0, .15f);
    w.materials[m.eye].maps[0] = 1 * 4096;
    m.wet = w.material({.35f, .22f, .18f}, 0, .07f);
    m.core = w.material({.30f, .27f, .24f}, 0, .9f, 10);
    m.hair[0] = w.material({.80f, .75f, .67f}, 0, .45f, 11);
    m.hair[1] = w.material({.62f, .57f, .50f}, 0, .45f, 11);
    m.hair[2] = w.material({.90f, .87f, .81f}, 0, .45f, 11);
    m.oil = w.material({.640f, .330f, .022f}, 0, .30f);
    m.thread = w.material({.30f, .15f, .02f}, 0, .6f);
    m.dark = w.material({.050f, .040f, .034f}, 0, .7f);
    m.cloth = w.material({.040f, .062f, .100f}, 0, .85f, 10);
    m.brass = w.material({.74f, .43f, .15f}, .95f, .26f, 2);
    m.bright = w.material({.86f, .56f, .23f}, .95f, .17f, 2);
    m.steel = w.material({.20f, .20f, .21f}, .9f, .38f, 2);
    m.glass = w.material({.0008f, .0010f, .0010f}, .0f, .08f, 3);
    m.lens = w.material({.010f, .012f, .014f}, .45f, .07f, 3);
    m.drop = w.material({.012f, .014f, .015f}, .0f, .07f, 3);
    m.wood = w.material({.055f, .042f, .034f}, 0, .48f);
    m.stone = w.material({.20f, .21f, .22f}, 0, .7f);
    m.sea = w.material({.010f, .022f, .030f}, .35f, .10f, 12);
    m.flame = w.emitter({});
    m.mantle = w.material({}, 0, .5f, 9);
    const V lamps[5] = {
        {9.f, 3.9f, .9f}, {8.f, 5.4f, 2.2f}, {1.2f, 6.2f, 6.6f}, {8.4f, .9f, .35f}, {2.2f, 7.0f, 3.6f}};
    for (int i = 0; i < 5; ++i)
        m.lamp[i] = w.emitter(lamps[i] * 12.f); // most of it stays in the haze
    m.window = w.emitter({1900.f, 1600.f, 1000.f});

    dress(w, m);
    coat(w.fixed, m);
    Mesh& g = w.fixed;
    Random rnd{20};
    // The harbour across the water: lamps on the far quay, masts, a breakwater.
    quad(g, {-60, 3.5f, -1.7f}, {60, 3.5f, -1.7f}, {60, 90, -1.7f}, {-60, 90, -1.7f}, m.sea);
    for (int i = 0; i < 74; ++i) {
        float y = rnd.range(13.f, 34.f), x = rnd.range(-.42f, .42f) * y;
        float z = -1.5f + rnd.range(.2f, 1.f) * (i % 4 ? 1.7f : 4.6f);
        if (std::abs(x / y - .174f) < .045f)
            continue; // leave the lighthouse alone
        const u32 colour = m.lamp[int(std::pow(rnd.next(), 1.6f) * 4.99f)];
        sphere(g, {x, y, z}, rnd.range(.030f, .062f) * y / 20.f, colour, 6);
        if (i % 3 == 0)
            rod(g, {x, y + .2f, -1.8f}, {x, y + .2f, z + rnd.range(.1f, 1.2f)}, .035f, m.wood, 8);
    }
    for (int i = 0; i < 26; ++i) {
        const V size{rnd.range(2.f, 5.f), 2, rnd.range(1.f, 5.f)};
        box(g, {rnd.range(-19.f, 19.f), rnd.range(35.f, 40.f), -1.2f}, size, m.wood);
    }
    // The keeper's own tower on its rock, and its beam in the mist.
    const V tower{5.9f, 34.f, 0}, lamp = tower + Z * 3.75f;
    turned(g, tower,
           {{3.4f, -2.f},
            {2.2f, -1.1f},
            {1.1f, -.7f},
            {.78f, -.6f},
            {.50f, 3.1f},
            {.72f, 3.2f},
            {.72f, 3.3f},
            {.0f, 3.3f}},
           m.stone, 40);
    turned(g, tower, {{.44f, 4.2f}, {.52f, 4.24f}, {.26f, 4.6f}, {.0f, 4.8f}}, m.wood, 32);
    for (int i = 0; i < 8; ++i) {
        V d{.42f * std::cos(tau * float(i) / 8.f), .42f * std::sin(tau * float(i) / 8.f), 0};
        rod(g, tower + d + Z * 3.3f, tower + d + Z * 4.2f, .025f, m.wood, 8);
    }
    sphere(g, lamp, .20f, m.window, 16);
    // A beam only adds light. One soft picture of it on two long cards is enough.
    const u32 beam = w.material({}, 0, .5f, 9);
    w.textures[1].push_back(encode(256, [](float u, float v) {
        float across = (2.f * v - 1.f) * (1.f + .5f * u), along = std::exp(-4.6f * u) * ease(1.f, .50f, u);
        return V{.95f, .86f, .62f} *
               (along * std::exp(-5.f * across * across) * (.88f + .12f * wobble({u * 9.f, v * 4.f, 2.f})));
    }));
    w.materials[beam].maps[3] = 1 * 4096 + 1;
    w.materials[beam].lightScale = 1.15f;
    // The flame: blue where it leaves the wick, white in the middle, red at the tip.
    w.textures[1].push_back(encode(256, [](float, float v) {
        V hot = mix(V{1.f, .56f, .20f}, V{.95f, .24f, .035f}, ease(.45f, 1.f, v));
        return mix(V{.05f, .09f, .30f}, hot, ease(.02f, .24f, v));
    }));
    w.textures[1].push_back(encode(256, [](float u, float v) {
        float x = 2.f * u - 1.f, y = (v - .44f) / (v < .44f ? .44f : .56f), d = x * x + y * y;
        return V{1.f, .47f, .13f} * (std::exp(-4.5f * d) * std::pow(std::max(0.f, 1.f - d), 2.f));
    }));
    for (auto [id, slot, scale] : {std::tuple{m.flame, 2.f, 30.f}, std::tuple{m.mantle, 3.f, 1.6f}}) {
        w.materials[id].maps[3] = 1 * 4096 + slot;
        w.materials[id].lightScale = scale;
    }
    // A drop shows what is behind it. That is cheaper as a faint light of its own
    // than as refraction: warm near the lantern, moonlit elsewhere.
    std::vector<u32> lit;
    for (int i = 0; i < 8; ++i) {
        float near = std::pow(.60f, float(i));
        lit.push_back(
            w.material({.6f, .6f, .6f}, 0, .3f, 0, V{40.f, 20.f, 7.f} * near + V{1.6f, 2.9f, 3.7f}));
    }
    struct Drop {
        V at;
        float speed, size;
    };
    std::vector<Drop> rain;
    for (int i = 0; i < 1500; ++i) {
        // Some of it falls in the plane of focus, some close to the lens, most far
        // behind. In between, a drop would cross the lens on a crooked path.
        float pick = rnd.next();
        float y = pick < .34f   ? rnd.range(-.13f, -.03f)
                  : pick < .44f ? rnd.range(-1.05f, -.75f)
                                : rnd.range(2.0f, 4.2f);
        float far = std::max(1.f, (y + 1.9f) * .45f);
        float half = .30f + .33f * (y + 1.9f), x = rnd.range(-half, half);
        if (y < .1f && std::abs(x + .020f) < .055f * (y + 1.9f))
            continue; // none across the face
        const Drop drop{{x, y, rnd.range(0, 4.f)}, rnd.range(3.3f, 4.7f), rnd.range(.0007f, .0012f) * far};
        if (y > -.5f && y < .1f && std::abs(x - lanternAt.x) < .095f)
            continue; // the lantern has a roof
        rain.push_back(drop);
    }
    w.animate = [=](Pose& pose, double sec) {
        const float t = float(sec);
        auto& s = pose.stage;
        s.camera({.040f, -1.88f, -.060f}, {-.070f, 0, -.085f}, 69.f, 1.6f, 1.80f);
        s.environment({.006f, .016f, .030f}, {.030f, .070f, .095f}, {.030f, .064f, .084f}, .200f, 1.06f, .11f,
                      {.020f, .034f, .046f}, {.012f, .012f, .013f});
        s.rows[8] = {{t, 8, 0}, 0};
        // The lantern swings on its chain, its light with it.
        const float swing = .035f * std::sin(2.1f * t + .4f);
        const V pivot = lanternAt + Z * .60f, flame = pivot + rotate(lanternAt - pivot, Y, swing);
        const size_t first = pose.moving.vertices.size();
        lantern(pose.moving, m, {});
        for (size_t i = first; i < pose.moving.vertices.size(); ++i) {
            auto& v = pose.moving.vertices[i];
            v.p = rotate(v.p, Y, swing) + flame;
            v.n = rotate(v.n, Y, swing);
        }
        const float flicker = 1.f + .05f * std::sin(13.f * t) + .04f * std::sin(29.f * t + 1.f);
        s.light(flame + Z * .004f, {1.f, .56f, .235f}, .95f * flicker, .013f);
        // The globe also throws a soft share of it at his face.
        s.softbox({-.48f, -.66f, -.01f}, {0, -.05f, -.03f}, {1.f, .60f, .29f}, .42f * flicker, .26f, .26f);
        // Moonlight through the clouds behind him, a low cold bounce in front.
        s.softbox({.95f, 1.05f, .85f}, {0, 0, -.05f}, {.34f, .64f, .86f}, 8.5f, .9f, .9f);
        s.softbox({1.15f, -1.10f, .15f}, {0, 0, -.1f}, {.26f, .44f, .60f}, .85f, .7f, .9f);
        s.light({.42f, -1.55f, .30f}, {.62f, .80f, 1.f}, .55f, .05f); // the glint in his eyes
        s.light(lamp, {1.f, .88f, .62f}, 26.f, .21f);
        for (float way : {-1.f, 1.f}) { // the beam turns with its lamp
            V d = unit(rotate(X * way, Z, .62f + .5f * t) + Z * (.02f - .15f * way));
            V side = unit(cross(d, lamp - s.rows[0].xyz));
            u32 at = u32(pose.moving.vertices.size());
            for (int i = 0; i < 4; ++i) {
                float u = i & 1 ? 1.f : 0.f, v = i & 2 ? 1.f : -1.f;
                pose.moving.vertices.push_back(
                    {lamp + d * (.1f + 17.f * u) + side * (v * (.16f + 3.2f * u)), -Y, u, .5f + .5f * v});
            }
            pose.moving.faces.push_back({at, at + 1, at + 3, beam});
            pose.moving.faces.push_back({at, at + 3, at + 2, beam});
        }
        const V wind{-.55f, 0, -1.f};
        for (const auto& d : rain) {
            float fall = std::fmod(d.at.z + d.speed * t, 4.f);
            V p = V{d.at.x + .19f, d.at.y, 1.55f} + V{wind.x * .22f, 0, -1.f} * fall;
            V axis = unit(V{wind.x * .22f, 0, -1.f});
            int k = std::min(7, int(length(p - flame) / .075f));
            rod(pose.moving, p - axis * d.size * 3.2f, p + axis * d.size * 3.2f, d.size, lit[size_t(k)], 6,
                d.size * .7f);
        }
    };
    return w;
}
} // namespace forge
