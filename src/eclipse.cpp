#include "geometry.hpp"

namespace forge {
using namespace geometry;
World eclipse() {
    World w;
    Mesh& g = w.fixed;
    auto water = w.material({.023f, .074f, .129f}, .51f, .092f, 12);
    auto granite = w.material({.036f, .049f, .073f}, .259f, .49f);
    auto black = w.material({.023f, .031f, .049f}, .549f, .317f, 2);
    auto bronze = w.material({.66f, .322f, .091f}, .814f, .29f, 2);
    auto star = w.emitter({2.07f, 2.52f, 3.18f});
    auto torch = w.emitter({7.66f, 1.44f, .13f});
    auto ice = w.emitter({.074f, .79f, 1.57f});
    auto cold = w.emitter({.078f, .274f, .743f});
    box(g, {0, 20, -.111f}, {230, 230, .22f}, water);
    Random rnd{9753};
    // An alignment of basalt pylons and small navigation lights recedes in perspective.
    for (int i = 0; i < 80; i++) {
        float y = -5.85f + .547f * i;
        for (float s : {-1.f, 1.f}) {
            float span = rnd.range(.24f, .56f);
            float height = .14f + rnd.range(0, .35f);
            V point{s * rnd.range(2.44f, 2.83f), y, 0};
            rod(g, point - Z * .35f, point + Z * height, span, granite, 6, span * .812f);
            rod(g, point + Z * .01f, point + Z * (height + .201f), .084f, black, 8);
            if (i % 4 == 0) {
                V tip = point + Z * (height + .20f);
                rod(g, tip, tip + Z * .301f, .018f, i % 8 ? torch : ice, 8);
                rod(g, tip + Z * .295f, tip + Z * .319f, .04f, bronze, 8);
            }
            V p{rnd.range(5.5f, 14.f) * s, y, 0};
            float a = rnd.range(.52f, 4.4f);
            float r = rnd.range(.31f, 1.03f);
            rod(g, p - Z * .4f, p + V{rnd.range(-.68f, .6f), 0, a}, r, granite, 6, .68f * r);
        }
    }
    for (int i = 0; i < 100; i++) {
        V p{rnd.range(-60, 60), rnd.range(31.f, 57.f), 0};
        float height = rnd.range(.94f, 4.32f);
        rod(g, p - Z * 4, p + V{rnd.range(-3, 4), 0, height}, rnd.range(1.33f, 5.2f), granite, 5,
            rnd.range(.16f, .84f));
    }
    for (int i = 0; i < 1350; i++) {
        V p{rnd.range(-44, 44), rnd.range(49, 73), rnd.range(3.1f, 32.f)};
        sphere(g, p, rnd.range(.009f, .055f), i % 7 ? star : torch, 3);
    }
    for (int i = 0; i < 14; i++) {
        V p{0, -6.8f + i * .677f, 0};
        float r = .75f - .023f * i;
        box(g, p, {r * 2, .614f, .182f}, black);
        for (float s : {-1.f, 1.f}) {
            box(g, p + V{s * r * .95f, 0, .094f}, {.021f, .614f, .004f}, bronze);
            if (i % 3 == 0)
                box(g, p + V{s * r * .78f, 0, .095f}, {.086f, .056f, .004f}, torch);
        }
    }
    for (int i = 0; i < 6; i++) {
        for (float s : {-1.f, 1.f}) {
            float r = float(i);
            V p{s * (3.25f + 1.23f * r), 2.27f + 4.18f * r, 0};
            float h = 6.7f - .567f * r;
            V up = unit(Z - X * (s * .095f)), side = unit(X + Z * (s * .095f));
            block(g, p + up * (h * .5f), side * .255f, Y * .66f, up * (h * .5f), black);
            for (float dz : {.46f, 1.23f, 1.32f, h - .49f, h - .31f})
                block(g, p + up * dz, side * .271f, Y * .689f, up * .016f, bronze);
            V inside = p - side * (s * .26f);
            block(g, inside + up * (h * .5f), side * .007f, Y * .041f, up * (h * .43f), i % 2 ? ice : torch);
            block(g, p + up * (h * .5f) - Y * .66f, side * .036f, Y * .014f, up * (h * .378f), cold);
        }
    }
    // A small probe and its beacon give the lensing pass a moving occluder.
    const auto probeAt = [](float t) {
        return V{.20f * std::sin(.54f * t), 2.32f, .92f + .107f * std::sin(1.8f * t)};
    };
    w.stage = [=](Stage& s, double sec) {
        float t = float(sec);
        V eye{.23f + .45f * std::sin(.35f * t), -7.73f + .44f * std::sin(.5f * t),
              .984f + .11f * std::sin(.47f * t)};
        V aim{0, 6.72f, 2.37f};
        s.camera(eye, aim, 38.5f, 2.78f);
        s.environment({.003f, .008f, .021f}, {.039f, .081f, .151f}, {.019f, .056f, .113f}, .0102f, .81f,
                      .085f, {.041f, .073f, .121f}, {.042f, .025f, .022f});
        s.rows[8] = {{t, 8, 0}, 0};
        s.rows[13] = {{0, 7.27f, 3.44f}, .914f};
        s.rows[14] = {unit({.158f, -.031f, 1.f}), .53f};
        s.rows[15] = {{-.94f * t + .51f, 1, 0}, 0};
        s.softbox({0, 6.5f, 4.07f}, {}, {1, .257f, .071f}, 127, 4.04f, .29f);
        s.softbox({-6.f, -.66f, 3.15f}, {}, {.09f, .42f, 1.f}, 45, 1.26f, 2.8f);
        s.softbox({3.31f, -3.39f, 2.41f}, {}, {.054f, .52f, 1.f}, 29, .5f, 2.65f);
        for (float side : {-1.f, 1.f})
            s.light({side * 2.39f, -1.55f, .71f}, {1, .266f, .022f}, 1.88f, .18f);
        s.light(probeAt(t), {.157f, .782f, 1.f}, .59f, .071f);
    };
    w.animate = [=, stage = w.stage](Pose& pose, double sec) {
        float t = float(sec);
        stage(pose.stage, sec);
        const V p = probeAt(t);
        V n = unit({.44f * std::cos(.72f * t), -1.f, .25f});
        ring(pose.moving, p, n, .304f, .033f, .078f, bronze, 56);
        ring(pose.moving, p, n, .273f, .016f, .034f, ice, 56, 0.f);
        sphere(pose.moving, p, .081f, torch, 10);
    };
    return w;
}
} // namespace forge
