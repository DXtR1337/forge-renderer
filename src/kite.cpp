// SPDX-License-Identifier: MIT
// The Kite: a child in a yellow raincoat on a windy hill. The scene for --path ink.
// Everything is made by code. A part of the drawing that needs its own stroke has its own material:
// two fingers side by side, two locks of hair, the two halves of the coat. Units are metres.
#include "sculpt.hpp"

namespace forge {
using namespace geometry;
using namespace sculpt;
namespace {
V hex(u32 c) {
    return {float(c >> 16 & 255) / 255.f, float(c >> 8 & 255) / 255.f, float(c & 255) / 255.f};
}
V toLinear(V c) {
    return {std::pow(c.x, 2.2f), std::pow(c.y, 2.2f), std::pow(c.z, 2.2f)};
}
// A rigid placement: three unit axes and an origin.
struct Place {
    V x = X, y = Y, z = Z, o{};
    V turn(V v) const { return x * v.x + y * v.y + z * v.z; }
    V at(V p) const { return o + turn(p); }
};
Place spin(Place p, V axis, float angle) {
    p.x = rotate(p.x, axis, angle);
    p.y = rotate(p.y, axis, angle);
    p.z = rotate(p.z, axis, angle);
    return p;
}
void put(Mesh& out, const Mesh& part, const Place& place) {
    const u32 base = u32(out.vertices.size());
    for (auto v : part.vertices) {
        v.p = place.at(v.p);
        v.n = place.turn(v.n);
        out.vertices.push_back(v);
    }
    for (auto f : part.faces)
        out.faces.push_back({f.a + base, f.b + base, f.c + base, f.m});
}
V bezier(V a, V b, V c, V d, float t) {
    const float s = 1 - t;
    return a * (s * s * s) + b * (3 * s * s * t) + c * (3 * s * t * t) + d * (t * t * t);
}

struct Paints {
    u32 coat, coatLeft, sleeve, sleeveLeft, flap, cuff, button, lining;
    u32 skin, skinB, white, iris, pupil, spark, lash, blush, mouth, brow;
    u32 hair[3], scarf, scarfEnd[2], stripe, boot, sole, shorts;
    u32 wood, string, reel, kiteA, kiteB, spar, bow, line;
    u32 grass, meadow, tuft, blade, front, seed, flower, heart, hill[3], sea, glint, cloud, tower, band, gull;
};
struct Painter {
    World& w;
    u32 operator()(u32 light, u32 shade, u32 deep, float weight = 1, u32 line = 0x2a2030, float edge = .05f,
                   float rim = 1, bool flat = false, float fine = 0) {
        InkStyle s;
        s.light = hex(light);
        s.shade = hex(shade);
        s.deep = hex(deep);
        s.line = hex(line);
        s.weight = weight;
        s.edge = edge;
        s.rim = rim;
        s.flat = flat;
        s.fine = fine;
        w.inks.push_back(s);
        return w.material(toLinear(s.light), 0, .72f);
    }
};
Paints mixPaints(World& w) {
    Painter paint{w};
    Paints p;
    const u32 seam = 0x5a3424;
    p.coat = paint(0xf4bf3f, 0xd68a3c, 0xa35f38, 1, seam, .05f, .5f);
    p.coatLeft = paint(0xf4bf3f, 0xd68a3c, 0xa35f38, 1, seam, .05f, .5f);
    p.sleeve = paint(0xf4bf3f, 0xd68a3c, 0xa35f38, 1, seam, .05f, .5f);
    p.sleeveLeft = paint(0xf4bf3f, 0xd68a3c, 0xa35f38, 1, seam, .05f, .5f);
    p.flap = paint(0xf4bf3f, 0xd68a3c, 0xa35f38, .85f, seam);
    p.cuff = paint(0xf7cd5c, 0xdb9444, 0xa9653a, 1, seam);
    p.button = paint(0xfdf3dc, 0xd9c4b4, 0xa98f90, .8f, seam);
    p.lining = paint(0xb87a45, 0x8d5638, 0x6b3f32, 1, seam);
    const u32 fleshLine = 0x7a3b34;
    p.skin = paint(0xfad7b6, 0xe6a182, 0xc67a68, .9f, fleshLine, -.02f, .45f);
    p.skinB = paint(0xfad7b6, 0xe6a182, 0xc67a68, .9f, fleshLine, -.02f, .45f);
    p.white = paint(0xfffaf0, 0xe9dcd8, 0xd8c6c8, -1, fleshLine, -.4f, 0);
    p.iris = paint(0x35706f, 0x27545c, 0x1f424c, -1, 0x1d2a33, -.4f, 0);
    p.pupil = paint(0x16202b, 0x16202b, 0x16202b, -1, 0x16202b, 0, 0, true);
    p.spark = paint(0xffffff, 0xffffff, 0xffffff, -1, 0xffffff, 0, 0, true);
    p.lash = paint(0x2b1d2c, 0x2b1d2c, 0x2b1d2c, -1, 0x2b1d2c, 0, 0, true);
    p.blush = paint(0xf6b59a, 0xe08f78, 0xc67a68, -1, fleshLine, -.02f, 0);
    p.mouth = paint(0x8f4038, 0x8f4038, 0x7c352f, -1, 0x7c352f, 0, 0, true);
    p.brow = paint(0x4a2c33, 0x4a2c33, 0x4a2c33, -1, 0x4a2c33, 0, 0, true);
    for (u32& h : p.hair)
        h = paint(0x6a3f3c, 0x47282f, 0x331d27, .75f, 0x26141d, .16f, .7f, false, .6f);
    p.scarf = paint(0xdf4f41, 0xac3340, 0x7d2637, 1, 0x451622, .05f, .5f);
    for (u32& s : p.scarfEnd)
        s = paint(0xdf4f41, 0xac3340, 0x7d2637, 1, 0x451622, .0f, .4f, false, .6f);
    p.stripe = paint(0xfbefd6, 0xd9bfb4, 0xa98d92, .5f, 0x451622, .0f, .4f);
    p.boot = paint(0x2f8f88, 0x1f6470, 0x174a58, 1, 0x10303a);
    p.sole = paint(0xf3e6cb, 0xc7ae9f, 0x967e80, .9f, 0x10303a);
    p.shorts = paint(0x3d5a80, 0x2b3f63, 0x21304e, 1, 0x182138);
    p.wood = paint(0xc98f56, 0x96603f, 0x6e4433, .9f, 0x43281f);
    p.string = paint(0xf7ecd2, 0xcdb59f, 0x9c8480, .7f, 0x5a4038);
    p.reel = paint(0xdf4f41, 0xac3340, 0x7d2637, .9f, 0x451622);
    p.kiteA = paint(0xe8523f, 0xc13d45, 0x97313f, 1, 0x451622, -.25f);
    p.kiteB = paint(0xfdf1d8, 0xdcc6bd, 0xb39da3, 1, 0x451622, -.25f);
    p.spar = paint(0x8a5a3c, 0x8a5a3c, 0x6e4433, -1, 0x43281f, 0, 0, true, 1.5f);
    p.bow = paint(0x3d6fa3, 0x2f5284, 0x263f69, .9f, 0x182138, -.2f);
    p.line = paint(0x5b4653, 0x5b4653, 0x5b4653, -1, 0x5b4653, 0, 0, true, 3.f);
    p.grass = paint(0x94c652, 0x5b9b57, 0x43805a, 0, 0x2f5a45, .20f, 0);
    p.meadow = paint(0xa7d25c, 0x67a75a, 0x4a875b, 0, 0x2f5a45, .20f, 0);
    p.tuft = paint(0x79b14b, 0x4f8c53, 0x3a7252, 0, 0x2a5342, .10f, 0, false, 1.6f);
    p.blade = paint(0xbade6c, 0x79b25a, 0x4a8658, 0, 0x2f5a45, .10f, 0, false, 1.6f);
    p.front = paint(0x4d8a4c, 0x35704c, 0x2a5c48, 0, 0x1d4238, .10f, 0, false, 1.6f);
    p.seed = paint(0xb7b06a, 0x858a52, 0x5f6f48, 0, 0x4c5234, .0f, 0, false, 1.2f);
    p.flower = paint(0xfffaf0, 0xdcd6e2, 0xb6b2c8, 0, 0x5c5a78, -.3f, 0, false, 1.f);
    p.heart = paint(0xf6c445, 0xd9923e, 0xa9653a, 0, 0x5a3424, -.3f, 0);
    p.hill[0] = paint(0x86bd63, 0x5b9a6b, 0x4a8468, 0, 0x3a6b5c, .22f, 0);
    p.hill[1] = paint(0x79b07a, 0x5b957f, 0x4f8579, 0, 0x4c7f7a, .22f, 0);
    p.hill[2] = paint(0x7fb09a, 0x699c97, 0x5f8f90, 0, 0x5f8c94, .22f, 0);
    p.sea = paint(0x6fb1c9, 0x6fb1c9, 0x5c9dbb, 0, 0x6fb1c9, 0, 0, true);
    p.glint = paint(0xd8eef0, 0xd8eef0, 0xd8eef0, -1, 0xd8eef0, 0, 0, true, 3.f);
    p.cloud = paint(0xfffbf1, 0xc6d3e6, 0xaebfd9, 0, 0xaebfd9, .10f, 0);
    p.tower = paint(0xfdf6e8, 0xc9cbdc, 0xa3a9c4, .4f, 0x5c6484, .05f, 0);
    p.band = paint(0xdf5a4a, 0xb0424c, 0x8a3745, .4f, 0x5a2c3c, .05f, 0);
    p.gull = paint(0xffffff, 0xc9d3e4, 0x9fb0cc, .35f, 0x55607c, -.2f, 0, false, 2.f);
    return p;
}

// ---- Head. Origin between the ears, face towards -Y. ----
constexpr V skull{.107f, .110f, .118f};
float face(V p) {
    float d = egg(p, {0, .006f, .022f}, skull);
    d = join(d, egg(p, {0, -.022f, -.052f}, {.078f, .078f, .062f}), .055f);
    d = join(d, egg(p, {0, -.034f, -.088f}, {.036f, .040f, .024f}), .040f);
    d = join(d, cone(p, {0, -.108f, -.018f}, {0, -.119f, -.031f}, .0050f, .0075f), .014f);
    const V m = mirror(p, p.x < 0 ? -1.f : 1.f);
    d = join(d, egg(m, {.110f, .012f, -.012f}, {.012f, .020f, .028f}), .010f);
    return join(d, cone(p, {0, .016f, -.080f}, {0, .030f, -.130f}, .040f, .040f), .022f);
}
// The front of the face at (x, z), found by walking along +Y.
V faceAt(float x, float z, float lift) {
    V p{x, -.22f, z};
    for (int i = 0; i < 80; ++i)
        p.y += .8f * face(p);
    return p + slope(face, p, .004f) * lift;
}
// A flat shape painted on the face: polar outline around a centre, a fan with a ring in between.
void decal(Mesh& g, V c, const std::function<V(float)>& outline, float lift, u32 m, int n = 40) {
    const u32 base = u32(g.vertices.size());
    auto add = [&](float x, float z) {
        const V p = faceAt(x, z, lift);
        g.vertices.push_back({p, slope(face, p, .012f)});
    };
    add(c.x, c.z);
    for (int ring = 1; ring <= 3; ++ring)
        for (int i = 0; i < n; ++i) {
            const V o = outline(tau * float(i) / float(n)) * (float(ring) / 3.f);
            add(c.x + o.x, c.z + o.z);
        }
    for (int i = 0; i < n; ++i) {
        const u32 a = u32(i), b = u32((i + 1) % n);
        g.faces.push_back({base, base + 1 + a, base + 1 + b, m});
        for (u32 ring = 0; ring < 2; ++ring) {
            const u32 q = base + 1 + ring * u32(n);
            g.faces.push_back({q + a, q + u32(n) + a, q + u32(n) + b, m});
            g.faces.push_back({q + a, q + u32(n) + b, q + b, m});
        }
    }
}
// A brush mark on the face along points (x, z) with a swelling width.
void mark(Mesh& g, const std::vector<V>& line, float width, float lift, u32 m, float ends = 0) {
    const u32 base = u32(g.vertices.size());
    const int n = int(line.size());
    for (int i = 0; i < n; ++i) {
        const V a = line[size_t(std::max(0, i - 1))], b = line[size_t(std::min(n - 1, i + 1))],
                d = unit(b - a);
        const float t = float(i) / float(n - 1),
                    w = width * (ends + (1 - ends) * std::sqrt(std::max(0.f, 4 * t * (1 - t))));
        for (float s : {-.5f, 0.f, .5f}) {
            const V p = faceAt(line[size_t(i)].x - d.z * w * s, line[size_t(i)].z + d.x * w * s, lift);
            g.vertices.push_back({p, slope(face, p, .012f)});
        }
        if (i)
            for (u32 k = 0; k < 2; ++k) {
                const u32 q = base + u32(i) * 3 + k;
                g.faces.push_back({q - 3, q - 2, q + 1, m});
                g.faces.push_back({q - 3, q + 1, q, m});
            }
    }
}
Mesh makeHead(const Paints& m, bool blink) {
    Mesh g;
    skinOver(g, face, {-.135f, -.145f, -.19f}, {.135f, .135f, .155f}, .0042f, m.skin, [](V) { return V{}; });
    // Paint the face as one simple volume. Only the nose keeps its own relief.
    for (auto& v : g.vertices) {
        const V q{v.p.x, v.p.y - .004f, (v.p.z + .012f) * .82f};
        const float nose = std::exp(-square(v.p - V{0, -.118f, -.028f}) / (.017f * .017f));
        const float neck = ease(-.095f, -.125f, v.p.z);
        v.n = unit(mix(mix(unit(q), v.n, clamp01(1.1f * nose)), v.n, neck));
    }
    for (float s : {-1.f, 1.f}) {
        const V c{s * .0435f, 0, -.004f};
        auto oval = [](float w, float h) {
            return [=](float a) { return V{w * std::cos(a), 0, h * std::sin(a)}; };
        };
        decal(g, {s * .064f, 0, -.043f}, oval(.0185f, .0095f), .0006f, m.blush);
        if (blink) {
            std::vector<V> lid;
            for (int i = 0; i <= 14; ++i) {
                const float t = float(i) / 7.f - 1;
                lid.push_back({c.x + t * .0195f, 0, c.z - .010f - .0065f * (1 - t * t)});
            }
            mark(g, lid, .0052f, .0016f, m.lash, .25f);
        } else {
            decal(
                g, c,
                [](float a) {
                    const float x = std::cos(a), z = std::sin(a);
                    return V{.0185f * x, 0, (z > 0 ? .0215f : .0190f) * z * (1 - .10f * x * x)};
                },
                .0008f, m.white);
            const V look = c + V{.0030f, 0, .0030f};
            decal(g, look, oval(.0128f, .0168f), .0014f, m.iris);
            decal(g, look + V{0, 0, .0008f}, oval(.0070f, .0098f), .0019f, m.pupil);
            decal(g, look + V{-.0048f, 0, .0072f}, oval(.0037f, .0044f), .0024f, m.spark, 20);
            decal(g, look + V{.0046f, 0, -.0080f}, oval(.0019f, .0022f), .0024f, m.spark, 16);
            std::vector<V> lid;
            for (int i = 0; i <= 16; ++i) {
                const float t = float(i) / 8.f - 1, out = t * s;
                lid.push_back({c.x + t * .0215f, 0,
                               c.z + .0070f + .0150f * std::sqrt(std::max(0.f, 1 - t * t * .93f)) +
                                   (out > .8f ? .004f * (out - .8f) * 5 : 0)});
            }
            mark(g, lid, .0072f, .0030f, m.lash, .30f);
        }
        std::vector<V> brow;
        for (int i = 0; i <= 10; ++i) {
            const float t = float(i) / 5.f - 1;
            brow.push_back({s * (.046f + t * .020f), 0, .0415f + .0050f * (1 - t * t) - .0016f * t});
        }
        mark(g, brow, .0056f, .0012f, m.brow, .25f);
    }
    // A small open smile.
    decal(
        g, {.002f, 0, -.0625f},
        [](float a) {
            const float x = std::cos(a), z = std::sin(a);
            return V{.0145f * x, 0, z > 0 ? .0022f * z + .0030f * x * x : .0098f * z};
        },
        .0010f, m.mouth);
    return g;
}

// ---- Hair: a cap and chunky locks. Each vertex keeps its share of the wind in u. ----
void lock(Mesh& g, V a, V b, V c, V d, float width, float thick, V up, u32 m) {
    const u32 base = u32(g.vertices.size());
    constexpr int along = 18, around = 12;
    for (int j = 0; j <= along; ++j) {
        const float t = float(j) / along, e = .02f;
        const V p = bezier(a, b, c, d, t),
                f = unit(bezier(a, b, c, d, std::min(1.f, t + e)) - bezier(a, b, c, d, std::max(0.f, t - e)));
        const V n = unit(up - f * dot(up, f)), s = cross(f, n);
        const float w =
            std::pow(std::max(0.f, 1 - std::pow(t, 2.2f)), .8f) * (.72f + .28f * std::min(1.f, t * 4)) +
            .012f;
        for (int i = 0; i < around; ++i) {
            const float q = tau * float(i) / around, x = std::cos(q), y = std::sin(q);
            g.vertices.push_back({p + s * (x * width * w) + n * (y * thick * w),
                                  unit(s * (x / width) + n * (y / thick)), t, 0});
        }
        if (j)
            for (u32 i = 0; i < u32(around); ++i) {
                const u32 k = base + u32(j - 1) * around, r = (i + 1) % around;
                g.faces.push_back({k + i, k + r, k + r + around, m});
                g.faces.push_back({k + i, k + r + around, k + i + around, m});
            }
    }
}
Mesh makeHair(const Paints& m) {
    Mesh g;
    auto cap = [](V p) {
        const float shell = egg(p, {0, .010f, .024f}, skull + V{.012f, .012f, .013f});
        const float opening = egg(p, {.004f, -.128f, -.040f}, {.094f, .092f, .098f});
        return carve(std::max(shell, -.075f - p.z), opening, .010f);
    };
    skinOver(g, cap, {-.14f, -.13f, -.11f}, {.14f, .15f, .165f}, .0045f, m.hair[0], [](V) { return V{}; });
    // The fringe starts at a parting on the left and is pushed across the forehead by the wind.
    const V top{-.030f, -.060f, .132f};
    lock(g, top, {-.062f, -.108f, .122f}, {-.098f, -.125f, .070f}, {-.106f, -.104f, .012f}, .024f, .011f,
         {-.2f, -1, .3f}, m.hair[1]);
    lock(g, top, {-.036f, -.120f, .126f}, {-.056f, -.146f, .078f}, {-.046f, -.132f, .034f}, .023f, .011f,
         {0, -1, .3f}, m.hair[2]);
    lock(g, top, {-.004f, -.122f, .130f}, {-.004f, -.150f, .084f}, {.022f, -.136f, .036f}, .024f, .012f,
         {0, -1, .3f}, m.hair[1]);
    lock(g, top, {.030f, -.112f, .132f}, {.046f, -.140f, .092f}, {.080f, -.118f, .040f}, .025f, .012f,
         {.2f, -1, .3f}, m.hair[2]);
    lock(g, top, {.052f, -.092f, .134f}, {.096f, -.108f, .096f}, {.132f, -.076f, .040f}, .024f, .012f,
         {.5f, -1, .4f}, m.hair[1]);
    // Sides and back lift towards +X, downwind.
    lock(g, {-.098f, -.030f, .070f}, {-.126f, -.054f, .030f}, {-.122f, -.064f, -.040f},
         {-.092f, -.082f, -.082f}, .024f, .012f, {-1, -.3f, 0}, m.hair[2]);
    lock(g, {-.108f, .000f, .060f}, {-.132f, -.010f, .010f}, {-.126f, -.014f, -.060f},
         {-.096f, -.030f, -.112f}, .028f, .014f, {-1, 0, 0}, m.hair[1]);
    lock(g, {-.100f, .044f, .050f}, {-.120f, .056f, -.010f}, {-.104f, .052f, -.080f}, {-.060f, .030f, -.128f},
         .032f, .015f, {-1, .4f, 0}, m.hair[2]);
    lock(g, {-.050f, .098f, .050f}, {-.054f, .126f, -.020f}, {-.020f, .118f, -.090f}, {.050f, .096f, -.122f},
         .036f, .017f, {-.3f, 1, 0}, m.hair[1]);
    lock(g, {.012f, .104f, .060f}, {.036f, .134f, -.004f}, {.096f, .128f, -.066f}, {.176f, .096f, -.074f},
         .036f, .017f, {.2f, 1, 0}, m.hair[2]);
    lock(g, {.068f, .084f, .076f}, {.116f, .110f, .030f}, {.176f, .104f, -.020f}, {.236f, .066f, .000f},
         .034f, .016f, {.6f, 1, .2f}, m.hair[1]);
    lock(g, {.092f, .040f, .086f}, {.142f, .050f, .050f}, {.194f, .036f, .020f}, {.252f, .000f, .048f}, .032f,
         .015f, {1, .3f, .3f}, m.hair[2]);
    lock(g, {.100f, .006f, .070f}, {.138f, -.004f, .018f}, {.168f, -.018f, -.040f}, {.214f, -.044f, -.052f},
         .030f, .014f, {1, 0, .2f}, m.hair[1]);
    lock(g, {.100f, -.030f, .078f}, {.130f, -.050f, .036f}, {.136f, -.062f, -.020f}, {.168f, -.086f, -.044f},
         .024f, .012f, {1, -.3f, .1f}, m.hair[2]);
    // One stubborn lock at the crown.
    lock(g, {-.004f, .010f, .140f}, {.012f, .012f, .182f}, {.050f, .006f, .200f}, {.094f, -.006f, .176f},
         .015f, .009f, {0, -1, .2f}, m.hair[1]);
    return g;
}

// ---- A fist around a rod along X. The back of the hand is up, the wrist behind. ----
Mesh makeFist(const Paints& m, float side) {
    Mesh g;
    constexpr float cell = .0026f;
    auto chart = [](V) { return V{}; };
    auto palm = [&](V p) {
        float d = egg(p, {0, .010f, .019f}, {.0385f, .0270f, .0150f});
        d = join(d, cone(p, {0, .030f, .012f}, {0, .078f, .006f}, .0235f, .0230f), .016f);
        return carve(d, length(V{0, p.y, p.z}) - .0095f, .003f);
    };
    skinOver(g, palm, {-.055f, -.03f, -.03f}, {.055f, .11f, .05f}, cell, m.skin, chart);
    for (int i = 0; i < 4; ++i) {
        const float x = side * (-.0275f + .0183f * float(i)), long_ = i == 0 ? .86f : i == 3 ? .92f : 1.f;
        const V a{x, -.0060f, .0235f}, b{x, -.0225f * long_ - .001f, .0130f}, c{x, -.0225f * long_, -.0095f},
            d{x, -.0060f, -.0195f};
        auto finger = [=](V p) {
            return join(join(cone(p, a, b, .0096f, .0094f), cone(p, b, c, .0094f, .0088f), .004f),
                        cone(p, c, d, .0088f, .0078f), .004f);
        };
        skinOver(g, finger, {x - .014f, -.040f, -.034f}, {x + .014f, .012f, .040f}, cell,
                 i % 2 ? m.skin : m.skinB, chart);
    }
    const V a{side * .034f, .024f, .004f}, b{side * .040f, .002f, -.016f}, c{side * .024f, -.018f, -.0225f};
    auto thumb = [=](V p) {
        return join(cone(p, a, b, .0125f, .0108f), cone(p, b, c, .0108f, .0090f), .005f);
    };
    const V lo = smaller(a, smaller(b, c)) - V{.016f, .016f, .016f},
            hi = larger(a, larger(b, c)) + V{.016f, .016f, .016f};
    skinOver(g, thumb, lo, hi, cell, m.skinB, chart);
    return g;
}
Mesh makeReel(const Paints& m) {
    Mesh g;
    rod(g, {-.185f, 0, 0}, {.185f, 0, 0}, .0105f, m.wood, 24);
    for (float s : {-1.f, 1.f}) {
        sphere(g, {s * .185f, 0, 0}, .0135f, m.wood, 12);
        rod(g, {s * .046f, 0, 0}, {s * .058f, 0, 0}, .058f, m.reel, 48);
    }
    rod(g, {-.047f, 0, 0}, {.047f, 0, 0}, .040f, m.string, 40);
    return g;
}
Mesh makeBoots(const Paints& m) {
    Mesh g;
    for (float s : {-1.f, 1.f}) {
        const V at{s * .078f, s * .030f - .01f, 0};
        const float toe = s * .30f;
        auto local = [=](V p) { return rotate(p - at, Z, -toe); };
        auto boot = [=](V w) {
            const V p = local(w);
            float d = cone(p, {0, .012f, .060f}, {0, .010f, .235f}, .050f, .056f);
            d = join(d, egg(p, {0, -.048f, .046f}, {.050f, .088f, .046f}), .040f);
            d = std::max(d, .020f - p.z);
            return std::max(d, p.z - .240f);
        };
        auto sole = [=](V w) {
            const V p = local(w);
            const float d = join(egg(p, {0, -.050f, .020f}, {.057f, .097f, .06f}),
                                 egg(p, {0, .016f, .02f}, {.054f, .054f, .06f}), .03f);
            return std::max(std::max(d, -p.z), p.z - .026f);
        };
        auto cuff = [=](V w) {
            const V p = local(w) - V{0, .010f, .232f};
            const float r = std::sqrt(p.x * p.x + p.y * p.y) - .056f;
            return std::sqrt(r * r + p.z * p.z * .35f) - .0115f;
        };
        auto leg = [=](V w) {
            return cone(local(w), {0, .010f, .20f}, {-s * .008f, .006f, .60f}, .038f, .056f);
        };
        auto shorts = [=](V w) {
            const V p = local(w);
            return std::max(cone(p, {0, .008f, .42f}, {-s * .020f, .006f, .56f}, .078f, .066f), .425f - p.z);
        };
        auto chart = [](V) { return V{}; };
        const V lo = at - V{.15f, .17f, .01f}, hi = at + V{.15f, .15f, .30f};
        skinOver(g, boot, lo, hi, .006f, m.boot, chart);
        skinOver(g, sole, lo, hi, .005f, m.sole, chart);
        skinOver(g, cuff, lo + V{0, 0, .17f}, hi, .005f, m.sole, chart);
        skinOver(g, leg, lo + V{0, 0, .18f}, hi + V{0, 0, .36f}, .007f, s < 0 ? m.skin : m.skinB, chart);
        skinOver(g, shorts, lo + V{0, 0, .38f}, hi + V{0, 0, .46f}, .008f, m.shorts, chart);
    }
    return g;
}

// ---- Land and sky ----
float land(float x, float y) {
    const float r = x * x * .012f + y * y * (y > 0 ? .010f : .004f);
    return .10f * std::sin(x * .55f + 1.f) * std::sin(y * .43f + .4f) +
           .035f * wobble({x * .9f, y * .9f, 3.f}) * clamp01(length({x, y, 0}) - .6f) - r - .0385f;
}
// A leaf that rises and bows over with the wind, one stroke of a pointed brush.
void bladeAt(Mesh& g, V root, V lean, float height, float width, u32 m) {
    const V top = root + Z * height + lean, bend = root + Z * (height * .72f) + lean * .22f;
    const V side = unit(cross(top - root, V{.2f, -1, .1f})), n = unit(cross(side, top - root));
    const V normal = unit(n * (n.y > 0 ? -1.f : 1.f) + Z * .5f);
    const u32 k = u32(g.vertices.size());
    constexpr u32 steps = 6;
    for (u32 i = 0; i <= steps; ++i) {
        const float t = float(i) / steps, s = 1 - t;
        const V p = root * (s * s) + bend * (2 * s * t) + top * (t * t);
        const float half =
            .5f * width * (i == steps ? 0.f : std::min(1.f, .62f + 1.3f * t) * std::pow(s, .72f));
        g.vertices.push_back({p - side * half, normal});
        g.vertices.push_back({p + side * half, normal});
        if (i) {
            const u32 q = k + i * 2;
            g.faces.push_back({q - 2, q - 1, q + 1, m});
            g.faces.push_back({q - 2, q + 1, q, m});
        }
    }
}
struct Blade {
    V root;
    float height, width, phase;
    u32 m;
    float fan = 0;
    bool seeds = false;
};
void grow(Mesh& still, std::vector<Blade>& live, const Paints& m) {
    Random random{77};
    // Tufts, denser near the camera. The ones beside the child sway, the rest are part of the set.
    for (int i = 0; i < 560; ++i) {
        const float y = -1.5f + 11.f * std::pow(random.next(), 1.5f),
                    x = random.range(-1.f, 1.f) * (2.2f + (y + 1.5f) * .85f);
        // They gather in drifts and leave open ground between them.
        if (wobble({x * 1.1f, y * .8f, 9.f}) < random.range(-.35f, .15f) ||
            length({x + .3f, y + .02f, 0}) < .26f)
            continue;
        const float size = random.range(.09f, .21f);
        const bool near = length({x + .3f, y, 0}) < 1.5f;
        const int n = 6 + int(random.next() * 5);
        for (int k = 0; k < n; ++k) {
            const float fan = (float(k) + .5f) / float(n) * 2 - 1, r = size * .20f, bx = x + r * fan,
                        by = y - r * random.range(-.6f, .6f);
            const float tall = size * (1.f - .45f * fan * fan) * random.range(.8f, 1.15f);
            Blade b{{bx, by, land(bx, by) - .012f}, tall,      size * random.range(.11f, .16f), x * 2.1f + y,
                    k % 3 == 1 ? m.blade : m.tuft,  .40f * fan};
            if (near)
                live.push_back(b);
            else
                bladeAt(still, b.root, V{tall * (.42f + b.fan + random.range(-.08f, .08f)), 0, 0}, tall,
                        b.width, b.m);
        }
    }
    // A few tall stalks close to the eye frame the view.
    for (int i = 0; i < 34; ++i) {
        const float y = random.range(-2.75f, -2.05f), side = i % 5 < 2 ? 1.f : -1.f,
                    x = side * random.range(.72f, 1.55f) * (y + 4.35f) * .62f;
        const float tall = random.range(.40f, .60f) + .07f * std::abs(x);
        const bool stalk = i % 4 == 0;
        live.push_back({{x, y, land(x, y) - .02f},
                        tall * (stalk ? 1.12f : 1.f),
                        stalk ? .010f : random.range(.022f, .034f),
                        x * 2.1f + y,
                        m.front,
                        random.range(-.10f, .10f),
                        stalk});
    }
    for (int i = 0; i < 52; ++i) {
        const float y = -1.2f + 6.5f * std::pow(random.next(), 1.4f),
                    x = random.range(-1.f, 1.f) * (2.0f + (y + 1.2f) * .8f);
        if (length({x + .3f, y, 0}) < .30f)
            continue;
        const float h = random.range(.06f, .12f);
        const V foot{x, y, land(x, y) - .01f}, top = foot + V{h * .35f, 0, h};
        rod(still, foot, top, .0022f, m.tuft, 6);
        const V n = unit(V{.25f, -.72f, .62f}), a = tangent(n), b = cross(n, a);
        for (int k = 0; k < 7; ++k) {
            const float t = tau * float(k) / 7.f;
            const V d = a * std::cos(t) + b * std::sin(t);
            const u32 at = u32(still.vertices.size());
            const V e = cross(n, d) * .0062f;
            for (V p : {top, top + d * .011f - e, top + d * .021f - e * .6f, top + d * .021f + e * .6f,
                        top + d * .011f + e})
                still.vertices.push_back({p, n});
            for (u32 q = 1; q < 4; ++q)
                still.faces.push_back({at, at + q, at + q + 1, m.flower});
        }
        sphere(still, top + n * .002f, .0062f, m.heart, 8);
    }
}
void cumulus(Mesh& g, V at, float size, u32 seed, u32 m) {
    Random random{seed};
    struct Puff {
        V c;
        float r;
    };
    std::vector<Puff> puffs;
    for (int i = 0; i < 15; ++i) {
        const float x = random.range(-1.f, 1.f), body = 1 - x * x;
        const float r = (.16f + .20f * body) * random.range(.75f, 1.15f);
        puffs.push_back(
            {{x * .95f, random.range(-.16f, .16f), r * .55f + body * random.range(.0f, .42f)}, r});
    }
    auto shape = [&](V p) {
        const V q = (p - at) / size;
        float d = 1e9f;
        for (const auto& c : puffs)
            d = join(d, ball(q, c.c, c.r), .055f);
        return join(d, -.02f - q.z, .001f) < 0 && q.z < -.02f ? (-.02f - q.z) * size
                                                              : std::max(d, -.02f - q.z) * size;
    };
    skinOver(g, shape, at - V{1.45f, .75f, .25f} * size, at + V{1.45f, .75f, 1.25f} * size, size * .021f, m,
             [](V) { return V{}; });
}
struct Ridge {
    float far, depth, low, high, period, phase;
};
constexpr Ridge ridges[3]{
    {46, 26, -9.5f, 7.5f, 13.f, .6f}, {96, 40, -17.f, 13.5f, 26.f, 2.5f}, {210, 60, -31.f, 24.f, 47.f, 4.4f}};
float crest(int k, float x) {
    const auto& r = ridges[k];
    return r.low + std::max(0.f, r.high * (.55f + .30f * std::sin(x / r.period + r.phase) +
                                           .20f * std::sin(x / r.period * 2.3f + r.phase * 2.f)));
}
void landscape(Mesh& g, const Paints& m) {
    const u32 base = u32(g.vertices.size());
    constexpr int nx = 340, ny = 300;
    for (int j = 0; j <= ny; ++j)
        for (int i = 0; i <= nx; ++i) {
            const float x = -17.f + 34.f * float(i) / nx, y = -5.5f + 26.f * float(j) / ny, e = .05f;
            const V n = unit({land(x - e, y) - land(x + e, y), land(x, y - e) - land(x, y + e), 2 * e});
            g.vertices.push_back({{x, y, land(x, y)}, n});
        }
    // Two greens. A triangle on their border is cut along it, so the painted edge is not made of corners.
    auto shade = [&](u32 i) {
        const V v = g.vertices[i].p;
        return wobble({v.x * .75f, v.y * .55f, 5.f}) - .12f;
    };
    auto part = [&](std::array<u32, 3> f) {
        std::vector<u32> side[2];
        for (int k = 0; k < 3; ++k) {
            const u32 a = f[size_t(k)], b = f[size_t((k + 1) % 3)];
            const float x = shade(a), y = shade(b);
            side[x > 0].push_back(a);
            if ((x > 0) == (y > 0))
                continue;
            const Vertex p = g.vertices[a], q = g.vertices[b];
            const float t = x / (x - y);
            side[0].push_back(u32(g.vertices.size()));
            side[1].push_back(u32(g.vertices.size()));
            g.vertices.push_back({mix(p.p, q.p, t), unit(mix(p.n, q.n, t))});
        }
        for (int k = 0; k < 2; ++k)
            for (size_t i = 2; i < side[k].size(); ++i)
                g.faces.push_back({side[k][0], side[k][i - 1], side[k][i], k ? m.meadow : m.grass});
    };
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const u32 a = base + u32(j * (nx + 1) + i), b = a + u32(nx) + 1;
            part({a, a + 1, b + 1});
            part({a, b + 1, b});
        }
    for (int k = 0; k < 3; ++k) {
        const auto& r = ridges[k];
        sheet(
            g,
            [&](float u, float v) {
                const float x = (u - .5f) * r.far * 1.9f;
                return V{x, r.far + r.depth * (v - .5f), r.low + (crest(k, x) - r.low) * std::sin(pi * v)};
            },
            260, 14, m.hill[k], false);
    }
    quad(g, {-2600, 120, -30}, {2600, 120, -30}, {2600, 5200, -30}, {-2600, 5200, -30}, m.sea);
    // Light on the water, a little boat and somebody who keeps the light on the far shore.
    Random random{12};
    for (int i = 0; i < 90; ++i) {
        const float y = 250.f * std::pow(11.f, random.next()), x = random.range(-.62f, .66f) * y,
                    w = y * random.range(.008f, .030f), d = y * y * .0000060f + .5f;
        const u32 k = u32(g.vertices.size());
        for (V p : {V{x - w, y, -29.8f}, V{x, y - d, -29.8f}, V{x + w, y, -29.8f}, V{x, y + d, -29.8f}})
            g.vertices.push_back({p, Z});
        g.faces.push_back({k, k + 1, k + 2, m.glint});
        g.faces.push_back({k, k + 2, k + 3, m.glint});
    }
    const V boat{-104, 520, -30};
    auto sail = [&](V a, V b, V c) {
        const u32 k = u32(g.vertices.size());
        for (V p : {a, b, c})
            g.vertices.push_back({boat + p, V{0, -1, 0}});
        g.faces.push_back({k, k + 1, k + 2, m.tower});
    };
    sail({-.6f, 0, 3}, {-9.5f, 0, 3.6f}, {-.6f, 0, 23});
    sail({.6f, 0, 3}, {7.5f, 0, 3.4f}, {.6f, 0, 20});
    sheet(
        g,
        [&](float u, float v) {
            const float a = pi * u;
            return boat + V{10.f * std::cos(a) * (1.f - .25f * v), -2.f, 2.6f - 3.4f * v * std::sin(a)};
        },
        20, 4, m.band, false);
    const float far = 96.f, east = 42.f;
    const V foot{east, far, crest(1, east) - .35f};
    const std::pair<float, float> tower[] = {
        {1.55f, 0.f}, {1.38f, 2.f}, {1.22f, 4.f}, {1.08f, 6.f}, {.98f, 8.f}};
    for (int i = 0; i < 4; ++i)
        turned(g, foot, {tower[i], tower[i + 1]}, i % 2 ? m.band : m.tower, 28);
    turned(g, foot, {{0.f, 8.f}, {1.5f, 8.f}, {1.5f, 8.35f}, {0.f, 8.35f}}, m.band, 28);
    turned(g, foot, {{.78f, 8.35f}, {.78f, 9.7f}, {0.f, 9.7f}}, m.tower, 28);
    turned(g, foot, {{1.15f, 9.7f}, {0.f, 10.8f}}, m.band, 28);
    cumulus(g, {-66, 190, 14}, 34, 5, m.cloud);
    cumulus(g, {38, 230, 10}, 40, 21, m.cloud);
    cumulus(g, {128, 250, 26}, 30, 9, m.cloud);
    cumulus(g, {-150, 260, 34}, 26, 40, m.cloud);
    cumulus(g, {6, 300, 74}, 17, 33, m.cloud);
}
} // namespace

World kite() {
    World w;
    const Paints m = mixPaints(w);
    landscape(w.fixed, m);
    std::vector<Blade> blades;
    grow(w.fixed, blades, m);
    const Mesh open = makeHead(m, false), shut = makeHead(m, true), hair = makeHair(m), boots = makeBoots(m),
               right = makeFist(m, -1), left = makeFist(m, 1), reel = makeReel(m);

    w.stage = [](Stage& s, double seconds) {
        const float t = float(seconds);
        s.camera({-.02f + .10f * std::sin(t * .33f), -4.35f + .035f * t, .60f + .02f * std::sin(t * .41f)},
                 {.36f + .05f * std::sin(t * .33f), 0, 1.045f}, 36, 0);
        s.rows[8].xyz = {t, 8, 0};
        s.environment(toLinear(hex(0x4c95cc)), toLinear(hex(0xd9edec)), toLinear(hex(0xcfe4ec)), .0007f, 1.f,
                      .4f, {.30f, .36f, .44f}, {.16f, .20f, .12f});
        s.light(unit({-.58f, -.52f, .72f}), {1.f, .93f, .80f}, 3.0f, -.01f);
        s.light(unit({.62f, .70f, .42f}), {1.f, .97f, .86f}, .7f, -.03f);
    };
    w.animate = [=, stage = w.stage](Pose& pose, double seconds) {
        const float t = float(seconds);
        Mesh& g = pose.moving;
        const float gust = .5f + .5f * std::sin(t * 1.35f + .4f), tug = std::sin(t * 2.1f);
        // Everything the child wears hangs on this frame: standing at the origin, turned to the kite and
        // leaning back against its pull.
        Place body;
        body.o = {-.30f, 0, land(-.30f, 0) + .004f};
        body = spin(body, Z, .30f);
        put(g, boots, body);
        const float lean = -.055f - .020f * gust;
        auto torso = [&](V p) { // bends from the hips up
            const float k = ease(.40f, .95f, p.z);
            return V{p.x + lean * k * (p.z - .40f) * 1.6f, p.y + .02f * k, p.z};
        };
        auto at = [&](V p) { return body.at(torso(p)); };

        // The coat: a bell with folds that wander along the hem, pressed against the windward side.
        auto coat = [&](float u, float v) {
            const float a = tau * u, c = std::sin(a), s = -std::cos(a); // u = 0 at the front
            const float z = .958f - .485f * v, shoulder = ease(0.f, .16f, v), hem = v * v;
            float rx = .046f + .092f * shoulder + .092f * std::pow(v, 1.3f),
                  ry = .044f + .046f * shoulder + .092f * std::pow(v, 1.3f);
            const float fold = std::cos(7.f * a + 1.2f * std::sin(t * 4.2f + a) - t * 3.1f) * .013f * hem *
                               (.7f + .5f * gust);
            rx += fold;
            ry += fold;
            const float down = c > 0 ? c : .35f * c; // the leeward side flies
            V p{rx * c + hem * (.030f + .045f * gust) * down +
                    .018f * hem * std::sin(t * 5.2f - v * 3.f) * std::max(0.f, c),
                ry * s, z + hem * .030f * std::max(0.f, c) * (gust + .3f)};
            return at(p);
        };
        sheet(g, [&](float u, float v) { return coat(u * .5f, v); }, 64, 44, m.coat, false);
        sheet(g, [&](float u, float v) { return coat(.5f + u * .5f, v); }, 64, 44, m.coatLeft, false);
        auto onCoat = [&](float u, float v, float lift) {
            const float e = .004f;
            const V n = unit(cross(coat(u, v + e) - coat(u, v - e), coat(u + e, v) - coat(u - e, v)));
            return coat(u, v) + n * lift;
        };
        const V outward = onCoat(0, .5f, .01f) - coat(0, .5f);
        const float out = dot(outward, body.y) < 0 ? 1.f : -1.f;
        for (int i = 0; i < 4; ++i) {
            const V p = onCoat(.018f, .20f + .19f * float(i), .002f * out),
                    q = onCoat(.018f, .20f + .19f * float(i), .008f * out);
            rod(g, p, q, .0125f, m.button, 20);
        }
        for (float side : {-1.f, 1.f})
            sheet(
                g,
                [&](float u, float v) {
                    const float x = 2 * u - 1, y = 2 * v - 1, r = .30f; // rounded corners
                    const float cx = x * (1 - r * .22f * y * y * std::abs(x)),
                                cv = y * (1 - r * .22f * x * x * std::abs(y));
                    return onCoat(side * (.118f + .036f * cx), .635f + .036f * cv, .0045f * out);
                },
                14, 10, m.flap, false);

        // Collar and hood.
        sheet(
            g,
            [&](float u, float v) {
                const float a = tau * u, b = tau * v;
                const float r = .064f + .020f * std::cos(b);
                return at({r * std::sin(a) * 1.05f, .012f - r * std::cos(a) * .95f,
                           .952f + .026f * std::sin(b) - .016f * std::cos(a)});
            },
            48, 16, m.cuff, true);
        sheet(
            g,
            [&](float u, float v) {
                const float a = tau * u, b = pi * v, r = std::sin(b);
                return at({.112f * r * std::cos(a), .088f + .050f * r * std::sin(a) + .020f * std::cos(b),
                           .905f + .074f * std::cos(b)});
            },
            32, 16, m.flap, true);

        // The reel leads, the hands sit on it and the sleeves reach for the hands.
        const V kite{1.42f + .20f * std::sin(t * .9f), 1.15f + .10f * std::sin(t * .63f),
                     2.22f + .10f * std::sin(t * 1.27f + .5f)};
        Place grip = body;
        grip = spin(grip, body.y, -.10f + .05f * tug);
        grip = spin(grip, body.x, .10f + .06f * gust);
        grip.o = body.at({.030f + .008f * tug, -.215f, .735f + .010f * tug});
        put(g, reel, grip);
        struct Arm {
            const Mesh* hand;
            float side;
            u32 sleeve;
        };
        for (const Arm& arm : {Arm{&right, -1, m.sleeve}, Arm{&left, 1, m.sleeveLeft}}) {
            Place hand = grip;
            hand = spin(hand, grip.z, -arm.side * .16f);
            hand.o = grip.at({arm.side * .118f, 0, 0});
            put(g, *arm.hand, hand);
            const V wrist = hand.at({0, .062f, .008f}), into = hand.turn({0, 1, .06f});
            const V shoulder = at({arm.side * .098f, .004f, .888f});
            const V elbow = body.at({arm.side * .222f, .010f, .660f});
            auto path = [&](float q) {
                return bezier(shoulder, mix(shoulder, elbow, .95f), wrist + into * .15f + V{0, 0, -.045f},
                              wrist, q);
            };
            auto tube = [&](float u, float v, float from, float to, float swell) {
                const float q = from + (to - from) * v, e = .01f;
                const V along = unit(path(std::min(1.f, q + e)) - path(std::max(0.f, q - e)));
                const V x = unit(cross(along, body.y)), y = cross(along, x);
                const float a = tau * u, bulge = std::exp(-square(V{q - .52f, 0, 0}) / .012f);
                float r = .056f - .014f * ease(0.f, .5f, q) + .006f * ease(.6f, 1.f, q) + swell;
                r += .0012f * bulge * std::sin(q * 44.f + 2.f * std::sin(a)) +
                     .009f * gust * ease(.1f, .5f, q) * std::max(0.f, std::cos(a + 1.f)) * std::sin(pi * q);
                r *= ease(-.05f, .06f, q);
                return path(q) + (x * std::cos(a) + y * std::sin(a)) * r;
            };
            sheet(g, [&](float u, float v) { return tube(u, v, 0, .93f, 0); }, 36, 60, arm.sleeve, true);
            sheet(
                g,
                [&](float u, float v) { // the cuff rolls inwards at its edge
                    const float q = std::min(1.f, v * 1.25f), in = ease(.80f, 1.f, v);
                    return tube(u, q, .885f, 1.f, .0065f - .024f * in);
                },
                36, 12, m.cuff, true);
        }

        // Head, looking up along the line.
        Place head = body;
        head = spin(head, body.z, .16f + .03f * std::sin(t * .9f));
        head = spin(head, head.x, -.20f - .03f * std::sin(t * 1.27f));
        head = spin(head, head.y, .07f);
        head.o = at({.004f, -.010f, 1.105f});
        const float wink = std::fmod(t + 1.1f, 3.4f);
        put(g, wink < .17f ? shut : open, head);
        const size_t first = g.vertices.size();
        put(g, hair, head);
        for (size_t i = first; i < g.vertices.size(); ++i) {
            auto& v = g.vertices[i];
            const float k = v.u * v.u;
            if (k <= 0)
                continue;
            const float phase = t * 6.6f - v.u * 2.6f + v.p.y * 14.f + v.p.z * 5.f;
            v.p = v.p + (V{.020f, .004f, 0} * (gust + .4f * std::sin(phase)) +
                         V{0, .3f, 1} * (.016f * std::sin(phase))) *
                            k;
        }

        // Scarf: a coil around the neck and two ends that fly downwind.
        for (int coil = 0; coil < 2; ++coil)
            sheet(
                g,
                [&](float u, float v) {
                    const float a = tau * u, b = tau * v,
                                r = .070f + .006f * float(coil) + .0215f * std::cos(b);
                    const float z = .968f + .030f * float(coil) + .0205f * std::sin(b) -
                                    .010f * std::cos(a) * float(1 - coil) +
                                    .004f * std::sin(3 * a + float(coil));
                    return at({r * std::sin(a), .004f - r * std::cos(a) * .96f, z});
                },
                56, 16, m.scarf, true);
        for (int end = 0; end < 2; ++end) {
            const V root = at({.052f, .052f - .02f * float(end), .985f - .012f * float(end)});
            const float reach = end ? .42f : .66f, phase = end ? 2.3f : 0.f;
            auto spine = [&](float s) {
                const float k = s * reach, grow_ = s * (1.2f - .2f * s);
                return root + V{k * (.88f + .05f * gust), // downwind, so behind the string
                                .52f * k + (.030f + .02f * float(end)) * grow_ *
                                               std::sin(6.4f * s - t * 6.1f + phase + 1.1f),
                                (.16f - .34f * float(end)) * k +
                                    .062f * grow_ * std::sin(6.0f * s - t * 6.6f + phase)};
            };
            auto ribbon = [&](float u, float s) {
                const float twist = .55f + .75f * std::sin(3.1f * s - t * 3.2f + phase) * s,
                            half = .040f * (.72f + .28f * ease(0.f, .3f, s));
                const V across = V{0, std::sin(twist), std::cos(twist)};
                return spine(s) + across * ((u - .5f) * 2 * half);
            };
            const float cuts[] = {0, .62f, .70f, .76f, .84f, 1};
            for (int k = 0; k < 5; ++k)
                sheet(
                    g, [&](float u, float v) { return ribbon(u, cuts[k] + (cuts[k + 1] - cuts[k]) * v); }, 10,
                    k ? 8 : 48, k % 2 ? m.stripe : m.scarfEnd[end], false);
            for (int k = 0; k < 6; ++k) {
                const float u = (float(k) + .5f) / 6.f;
                const V a = ribbon(u, 1), d = unit(ribbon(u, 1) - ribbon(u, .97f));
                lock(g, a - d * .006f, a + d * .014f,
                     a + d * .028f + V{0, 0, .004f * std::sin(t * 9 + u * 9)},
                     a + d * .042f + V{0, 0, .010f * std::sin(t * 9 + u * 9)}, .0062f, .0045f, Z,
                     m.scarfEnd[end]);
            }
        }

        // The kite faces the wind, its line hangs a little.
        const V from = grip.at({0, 0, .040f}), pull = unit(kite - from);
        Place sail;
        sail.z = unit(V{.30f + .10f * std::sin(t * 1.7f), .10f, .93f});
        sail.y = unit(cross(sail.z, unit(cross(-pull + V{0, -.55f, 0}, sail.z)))) * -1.f;
        sail.x = cross(sail.y, sail.z);
        sail.o = kite;
        const V up{0, 0, .30f}, foot{0, 0, -.40f};
        for (float s : {-1.f, 1.f}) {
            const V wing{s * .27f, .045f, .06f};
            auto panel = [&](V a, V b, u32 paint) { // a slightly filled sail between two spars
                sheet(
                    g,
                    [&, a, b](float u, float v) {
                        const V p = a * ((1 - u) * v) + b * (u * v);
                        return sail.at(p + V{0, .030f * std::sin(pi * u) * v * (1.4f - v), 0});
                    },
                    14, 14, paint, false);
            };
            panel(up, wing, s < 0 ? m.kiteA : m.kiteB);
            panel(wing, foot, s < 0 ? m.kiteB : m.kiteA);
            rod(g, sail.at({0, -.004f, 0}), sail.at(wing + V{0, -.004f, 0}), .0042f, m.spar, 8);
        }
        rod(g, sail.at(up + V{0, -.005f, 0}), sail.at(foot + V{0, -.005f, 0}), .0046f, m.spar, 8);
        auto tail = [&](float s) {
            const float k = s * 1.15f;
            return sail.at(foot) + V{k * .52f + .055f * s * std::sin(5.4f * s - t * 5.1f), .10f * k,
                                     -k * .74f + .075f * s * std::sin(6.2f * s - t * 5.7f + .8f)};
        };
        for (int i = 0; i < 60; ++i)
            rod(g, tail(float(i) / 60), tail(float(i + 1) / 60), .0034f, m.spar, 6);
        for (int i = 0; i < 5; ++i) {
            const float s = .20f + .19f * float(i);
            const V c = tail(s), d = unit(tail(s + .01f) - tail(s - .01f)),
                    n = unit(cross(d, V{.2f, -1, .1f}));
            for (float side : {-1.f, 1.f})
                lock(g, c + n * (side * .052f), c + n * (side * .040f) + d * .002f, c + n * (side * .016f), c,
                     .021f, .006f, V{0, -1, 0}, i % 2 ? m.kiteB : m.bow);
        }
        // Thicker with distance, so the line stays one unbroken hair on the frame.
        V before = from;
        for (int i = 1; i <= 48; ++i) {
            const float s = float(i) / 48;
            const V p = mix(from, kite, s) + V{0, 0, -.20f * s * (1 - s)};
            rod(g, before, p, .0013f + .0004f * s, m.line, 6);
            before = p;
        }
        for (const auto& b : blades) {
            const float sway = .42f + b.fan + .17f * std::sin(t * 4.1f - b.phase * 1.7f) +
                               .07f * std::sin(t * 7.3f + b.phase * 3.f + b.fan * 6.f);
            const V over{b.height * sway, 0, 0};
            const float tall = b.height * (1 - .10f * sway);
            bladeAt(g, b.root, over, tall, b.width, b.m);
            if (b.seeds) {
                const V tip = b.root + Z * tall + over, down = unit(over * .78f + Z * (tall * .28f));
                for (int k = 0; k < 9; ++k) {
                    const V husk = tip - down * (.012f * float(k)), side = V{0, 0, 1} * (k % 2 ? 1.f : -1.f);
                    lock(g, husk, husk + down * .008f + side * .006f, husk + down * .018f + side * .010f,
                         husk + down * .030f + side * .010f, .0050f, .0032f, {0, -1, 0}, m.seed);
                }
            }
        }
        for (int i = 0; i < 3; ++i) { // gulls far out
            const float a = t * (.10f + .02f * float(i)) + float(i) * .55f,
                        flap = std::sin(t * (4.4f + .5f * float(i)) + float(i) * 2.f);
            const V c{-13.f + 5.5f * float(i) + 3.f * std::sin(a), 42.f + 4.f * float(i),
                      10.5f + 1.7f * float(i) + .5f * std::sin(a * 3)};
            for (float s : {-1.f, 1.f})
                lock(g, c, c + V{s * .30f, 0, .22f + .16f * flap}, c + V{s * .62f, .05f, .20f + .22f * flap},
                     c + V{s * 1.05f, .16f, .02f + .30f * flap}, .13f, .035f, {0, -.6f, 1}, m.gull);
        }
        stage(pose.stage, seconds);
    };
    return w;
}
} // namespace forge
