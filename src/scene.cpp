#include "geometry.hpp"

namespace forge {
using namespace geometry;

void Stage::camera(V eye, V target, float focalLength, float aperture, float focalDistance, float roll) {
    V z = unit(target - eye), x = unit(cross(z, Z)), y = cross(x, z);
    x = rotate(x, z, roll);
    y = rotate(y, z, roll);
    rows[0] = {eye, focalLength};
    rows[1] = {x, focalDistance > 0 ? focalDistance : length(target - eye)};
    rows[2] = {y, aperture > 0 ? focalLength * .0005f / aperture : 0.f};
    rows[3] = {z, 0};
}
void Stage::environment(V zenith, V horizon, V mist, float density, float exposure, float bloom, V up,
                        V down) {
    rows[4] = {zenith, density};
    rows[5] = {horizon, 1.f};
    rows[6] = {mist, 0};
    rows[7] = {{.86f, 1.10f, exposure}, bloom};
    rows[9] = {up, 0};
    rows[10] = {down, 0};
}
void Stage::light(V point, V tint, float energy, float radius, V right, V up) {
    auto& n = rows[8].xyz.z;
    if (n >= 32.f)
        throw std::runtime_error("Light budget exceeded");
    int i = 16 + int(n) * 4;
    rows[i] = {point, radius};
    rows[i + 1] = {tint, energy};
    rows[i + 2] = {right, 0};
    rows[i + 3] = {up, 0};
    n += 1;
}
void Stage::softbox(V point, V aim, V tint, float power, float width, float height) {
    V z = unit(aim - point), x = tangent(z), y = cross(z, x);
    light(point, tint, power, .44f * std::sqrt(width * height), x * (width * .5f), y * (height * .5f));
}
void Stage::spot(V forward, float inner, float outer) {
    Row* lamp = &rows[size_t(16 + 4 * (int(rows[8].xyz.z) - 1))];
    const V z = unit(forward), x = tangent(z);
    const float r = std::max(lamp->w, .0004f), scale = 1 / std::max(.001f, inner - outer);
    lamp[2] = {x * r, scale};
    lamp[3] = {cross(z, x) * r, std::abs(outer) < 1e-6f ? -1e-6f : -outer * scale};
}
void Stage::panel(V point, V tint, float energy, V right, V up) {
    light(point, tint, energy, .88f * std::sqrt(length(right) * length(up)), right, up);
    rows[size_t(18 + 4 * (int(rows[8].xyz.z) - 1))].w = 1;
}
float lampCone(const Stage& s, int lamp, V toLamp) {
    const Row &r = s.rows[size_t(18 + 4 * lamp)], &u = s.rows[size_t(19 + 4 * lamp)];
    if (r.w == 0)
        return 1;
    const float c = std::clamp(u.w - dot(toLamp, unit(cross(r.xyz, u.xyz))) * r.w, 0.f, 1.f);
    return u.w == 0 ? c : c * c;
}
u32 World::material(V color, float metal, float rough, int type, V emission) {
    Material m;
    m.base = {color, metal};
    m.glow = {emission, rough};
    m.kind = float(type);
    materials.push_back(m);
    return u32(materials.size() - 1);
}

static World dialScene(bool staticHub, bool detail = false) {
    World world;
    Mesh& g = world.fixed;
    const u32 brass = world.material({.75f, .358f, .112f}, .91f, .275f, 2);
    const u32 gold = world.material({.97f, .61f, .247f}, .85f, .202f);
    const u32 bronze = world.material({.292f, .110f, .041f}, .81f, .348f, 2);
    const u32 pearl = world.material({.82f, .72f, .55f}, .18f, .33f);
    const u32 enamel = world.material({.009f, .034f, .046f}, .53f, .182f);
    const u32 gunmetal = world.material({.049f, .082f, .107f}, .83f, .218f, 2);
    const u32 basalt = world.material({.023f, .038f, .050f}, .21f, .54f);
    const u32 floor = world.material({.028f, .055f, .066f}, .4f, .24f, 6);
    const u32 ivory = world.emitter({4.3f, 2.4f, 1.08f});
    const u32 fire = world.emitter({7.1f, 1.55f, .23f});
    const u32 ice = world.emitter({.167f, 2.35f, 3.8f});
    const u32 blue = world.emitter({.034f, .35f, .48f});
    const u32 filament = world.emitter({.79f, .32f, .086f});
    const u32 star = world.emitter({1.82f, .76f, .25f});
    const V c{0, 0, 1.604f}, axis = -Y;

    // A dark optical workshop. Points of light, rails and columns are geometry
    // so they appear through the lens and in reflections on the instrument.
    box(g, {0, 0, -.076f}, {44, 44, .15f}, floor);
    box(g, {0, 7.5f, 3.f}, {40, .18f, 9}, basalt);
    for (int i = -12; i <= 12; ++i) {
        float x = .648f * i;
        box(g, {x, 7.26f, 3}, {.45f, .13f, 7}, enamel);
        box(g, {x + .264f, 7.21f, 3}, {.022f, .023f, 7}, bronze);
        if (i % 4 == 0)
            box(g, {x - .094f, 7.18f, 3}, {.057f, .02f, 6}, blue);
    }
    for (int s : {-1, 1}) {
        float h = float(s);
        for (int j = 0; j < 7; j++) {
            float x = h * (2.68f + .67f * j), y = 2.f + j * .52f;
            rod(g, {x, y, 0}, {x, y, 8}, .198f, gunmetal, 24);
            for (float z : {.35f, 1.46f, 1.52f, 3.61f})
                ring(g, {x, y, z}, Z, .21f, .041f, .029f, brass, 24, 0);
            box(g, {x - h * .112f, y - .19f, 2.52f}, {.019f, .033f, 4.14f}, j % 3 == 0 ? filament : bronze);
            for (int k = 0; k < 8; ++k) {
                float z = .38f + .343f * k;
                box(g, {x + h * .32f, y, z}, {.38f, .085f, .081f}, bronze);
                if ((j + 2 * k) % 3 != 0)
                    sphere(g, {x + .26f * h, y - .11f, z}, .047f, star, 4);
            }
        }
        for (int j = 0; j < 5; j++) {
            float y = -1.f + .17f * j;
            rod(g, {h * 1.83f, y, 0}, {h * 1.83f, y, .48f + .12f * j}, .058f, bronze);
            ring(g, {h * 1.83f, y, .448f + .12f * j}, Z, .064f, .021f, .031f, gold, 16, 0);
        }
        rod(g, {h * 1.84f, -1.7f, .13f}, {h * 2.08f, 2.79f, .13f}, .09f, brass, 24);
    }
    for (float z : {.18f, .25f, 1.18f, 3.25f, 3.32f})
        box(g, {0, 5.75f, z}, {16, .092f, .05f}, bronze);
    for (float r : {3.44f, 3.51f, 3.71f, 3.88f, 3.9f})
        ring(g, {-.54f, 5.64f, .98f}, axis, r, .021f, .04f, r < 3.6f ? blue : brass, 128, 0);
    Random rng{7331};
    for (int j = 0; j < 178; j++) {
        V p{rng.range(-6, 6), rng.range(2, 7), rng.range(.1f, 5.f)};
        sphere(g, p, rng.range(.004f, .024f), j % 3 == 0 ? blue : star, 3);
    }

    // Machined foot and inlaid floor dial.
    for (float r : {1.23f, 1.30f, 1.72f, 2.12f, 2.15f, 3.2f})
        ring(g, {}, Z, r, .019f, .009f, brass, 160, 0);
    ticks(g, {0, 0, .005f}, Z, 1.46f, .012f, .106f, .009f, 120, bronze, gold);
    rod(g, {}, {0, 0, .137f}, 1.06f, enamel, 128, .956f);
    rod(g, {0, 0, .108f}, {0, 0, .31f}, .938f, gunmetal, 128, .636f);
    for (int i = 0; i < 5; i++) {
        const float z = .134f + i * .042f;
        ring(g, Z * z, Z, .912f - .06f * i, .076f, .027f, i == 1 ? fire : i % 2 ? bronze : brass, 128);
    }
    ring(g, {0, 0, .031f}, Z, 1.047f, .052f, .05f, gold);
    for (int i = 0; i < 14; i++) {
        float t = tau * i / 14;
        V a{std::cos(t), std::sin(t), 0};
        rod(g, a * .86f + Z * .143f, a * .572f + Z * .319f, .034f, brass, 8);
    }
    for (int s : {-1, 1}) {
        V side = X * float(s);
        V socket = c + side * 1.244f;
        for (float y : {-.192f, .192f}) {
            V foot = side * .755f + Y * y + Z * .198f;
            rod(g, foot, socket, .061f, brass, detail ? 48 : 20, .042f);
            rod(g, foot, foot + (socket - foot) * .35f, .082f, gunmetal, detail ? 48 : 20, .07f);
            sphere(g, foot, .086f, gold, 10);
        }
        rod(g, c + side * .981f, socket + side * .114f, .101f, bronze, detail ? 96 : 48);
        for (int j = 0; j < 4; j++)
            ring(g, socket + side * (.041f * j - .071f), side, .107f, .037f, .031f, j == 2 ? gold : brass,
                 detail ? 96 : 40);
        sphere(g, socket, .095f, gold, 14);
        rod(g, socket, socket + axis * .118f, .091f, brass, detail ? 96 : 40);
        rod(g, socket + axis * .114f, socket + axis * .132f, .061f, enamel, detail ? 96 : 40);
        rod(g, socket + axis * .131f, socket + axis * .135f, .032f, ice, detail ? 96 : 32);
        if (detail) {
            // Turned bezel, enamel recess, index screws and a fluted crown.
            // These are actual profiles. Their occlusion and reflections
            // belong to the scene and never depend on the renderer.
            ring(g, socket + axis * .116f, axis, .0775f, .026f, .011f, bronze, 96, .31f);
            ring(g, socket + axis * .122f, axis, .0875f, .007f, .005f, gold, 96, .30f);
            ring(g, socket + axis * .122f, axis, .0645f, .0045f, .005f, gold, 96);
            ring(g, socket + axis * .132f, axis, .046f, .0165f, .006f, gunmetal, 96, .22f);
            ring(g, socket + axis * .135f, axis, .0395f, .003f, .004f, gold, 96, .26f);
            ring(g, socket + axis * .135f, axis, .032f, .003f, .004f, bronze, 96);
            for (int j = 0; j < 24; ++j) {
                V along = polar(axis, j * tau / 24);
                V crossway = cross(axis, along);
                V pin = socket + along * .076f + axis * .122f;
                if (j % 6) {
                    block(g, pin, along * .0035f, crossway * .00078f, axis * .00095f, gold);
                } else {
                    rod(g, pin - axis * .001f, pin + axis * .002f, .00555f, gold, 18, .0043f);
                    block(g, pin + axis * .0021f, along * .0037f, crossway * .00069f, axis * .00021f, enamel);
                }
            }
            rod(g, socket + side * .107f, socket + side * .147f, .095f, gunmetal, 72, .089f);
            ring(g, socket + side * .119f, side, .094f, .007f, .006f, gold, 72);
            ring(g, socket + side * .146f, side, .089f, .010f, .007f, bronze, 72, .3f);
            for (int j = 0; j < 48; ++j) {
                V r = polar(side, tau * j / 48);
                block(g, socket + side * .134f + r * .0925f, r * .003f, cross(side, r) * .0028f, side * .009f,
                      brass);
            }
        }
    }
    // Outer bezel and individual indices.
    ring(g, c, axis, 1.117f, .146f, .148f, brass, 192);
    ring(g, c + axis * .073f, axis, 1.114f, .109f, .021f, enamel, 192);
    for (float r : {1.057f, 1.17f})
        ring(g, c + axis * .082f, axis, r, .011f, .023f, gold, 192);
    ticks(g, c + axis * .089f, axis, 1.116f, .008f, .041f, .011f, 180, gold, ivory);
    ring(g, c, axis, 1.016f, .017f, .089f, fire, 192, 0);
    for (int i = 0; i < 72; ++i) {
        float a = tau * i / 72;
        V rad = polar(axis, a);
        block(g, c + rad * 1.197f, rad * .028f, cross(axis, rad) * .022f, axis * .044f, bronze);
        if (i % 6 == 0) {
            V p = c + rad * 1.116f;
            rod(g, p + axis * .088f, p + axis * .115f, .031f, brass, detail ? 48 : 20);
            sphere(g, p + axis * .118f, .016f, pearl, detail ? 16 : 6);
            if (detail) {
                ring(g, p + axis * .113f, axis, .029f, .008f, .009f, gold, 40, .28f);
                ring(g, p + axis * .116f, axis, .0215f, .007f, .006f, enamel, 40, .3f);
                ring(g, p + axis * .119f, axis, .016f, .004f, .004f, gold, 40, .28f);
            }
        }
    }
    // Keep the historical stream and its face order unless the static partition is requested.
    auto pivot = [=](Mesh& mesh, int s) {
        rod(mesh, c + Z * (.867f * s), c + Z * (1.042f * s), .051f, brass, 20);
        sphere(mesh, c + Z * (.932f * s), .062f, gold, 10);
    };
    auto lamp = [=](Mesh& mesh) {
        sphere(mesh, c, .207f, fire, 28);
        ring(mesh, c, axis, .297f, .017f, .038f, ivory, 96, 0);
    };
    auto studs = [=](Mesh& mesh) {
        for (int s : {-1, 1})
            sphere(mesh, c + Z * (.305f * s), .058f, brass, 10);
    };
    if (staticHub) {
        for (int s : {-1, 1})
            pivot(g, s);
        lamp(g);
        studs(g);
    }
    world.stage = [=](Stage& camera, double seconds) {
        float t = float(seconds), phase = tau * t * .125f;
        camera.environment({.041f, .127f, .218f}, {.088f, .148f, .176f}, {.009f, .038f, .081f}, .030f, .971f,
                           .179f, {.052f, .08f, .13f}, {.052f, .031f, .022f});
        camera.rows[8] = {{t, 8, 0}, 0};
        V eye{2.16f + .97f * std::sin(phase), -5.85f + .225f * std::sin(phase),
              2.71f + .50f * std::sin(phase - .4f)};
        V aim = c - Z * .130f;
        camera.camera(eye, aim, 38.0f + 1.75f * std::sin(phase), .654f, length(aim - eye) - .18f,
                      -.022f * std::cos(phase));
        camera.softbox({-2.45f, -2.62f, 4.92f}, c, {1, .702f, .48f}, 38.f, 2.57f, 1.08f);
        camera.softbox({2.28f, 1.53f, 3.04f}, c, {.134f, .713f, 1.f}, 45.f, 1.23f, 3.22f);
        camera.softbox({-.47f, 3.89f, 2.50f}, c, {.09f, .48f, .65f}, 19.f, 4.16f, 1.3f);
        camera.softbox({2.36f, -2.91f, 1.13f}, c, {.63f, .78f, 1.f}, 7.22f, .62f, 1.5f);
        camera.light(c, {1.f, .26f, .04f}, 1.52f, .204f);
        camera.light({-1.6f, 1.2f, 1.93f}, {1, .315f, .124f}, 3.12f, .14f);
    };
    world.animate = [=, stage = world.stage](Pose& pose, double seconds) {
        Mesh& a = pose.moving;
        const float phase = tau * float(seconds) * .125f;
        stage(pose.stage, seconds);
        const V n1 = rotate(axis, Z, phase + 1.181f);
        const V n2 = rotate(rotate(axis, X, -phase * 2 - .74f), Z, .305f);
        const V dialZero = rotate(X, Z, .305f);
        const V n3 = rotate(rotate(axis, X, .86f), Z, phase * 2 - .29f);
        ring(a, c, n1, .922f, .071f, .105f, gold, 112);
        ring(a, c, n1, .956f, .012f, .036f, enamel, 112, 0);
        for (int s : {-1, 1}) {
            ring(a, c + n1 * (.053f * s), n1, .926f, .028f, .006f, bronze, 96, 0);
            if (!staticHub)
                pivot(a, s);
        }
        ring(a, c, n2, .761f, .088f, .091f, gunmetal, 128, .14f, dialZero);
        ticks(a, c + n2 * .049f, n2, .762f, .016f, .036f, .009f, 100, gold, ice, phase, dialZero);
        for (float dr : {-.044f, .044f})
            ring(a, c, n2, .76f + dr, .015f, .074f, brass, 96, .14f, dialZero);
        ring(a, c, n3, .603f, .036f, .061f, gold, 96);
        ring(a, c, n3, .566f, .013f, .016f, ice, 96, 0);
        // A captive incandescent pearl and its openwork cage.
        if (!staticHub)
            lamp(a);
        for (int i = 0; i < 4; i++) {
            V n = rotate(rotate(axis, X, .19f), Z, i * pi / 4 - phase);
            ring(a, c, n, .318f, .029f, .018f, brass, 72);
        }
        if (!staticHub)
            studs(a);
        for (int i = 0; i < 3; i++) {
            V norm = i == 0 ? n1 : i == 1 ? n2 : n3;
            float angle = i == 0 ? phase * 2 + .71f : i == 1 ? phase - 2.34f : -phase * 3 - 1.37f;
            V radial = polar(norm, angle, i == 1 ? dialZero : V{});
            V p = c + radial * (i == 0 ? .911f : i == 1 ? .76f : .605f);
            sphere(a, p, i == 0 ? .090f : .079f, i == 0 ? enamel : i == 1 ? gold : pearl, detail ? 24 : 16);
            ring(a, p, unit(radial + Z * .3f), i == 0 ? .092f : .08f, .010f, .018f, i == 0 ? gold : bronze,
                 48, .14f, norm);
        }
    };
    return world;
}
World meridian() {
    return dialScene(false);
}
World chronometer() {
    return dialScene(false, true);
}
World meridianStaticHub() {
    return dialScene(true);
}
} // namespace forge
