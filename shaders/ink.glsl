// SPDX-License-Identifier: MIT
// What a drawn frame is made of: how wide a stroke is, where a tone turns, how a rim of light sits
// inside an outline. Plain functions without images or buffers, valid in GLSL ES 3.00 as well, so a
// WebGL 2 viewer can include this file as it is.

// A stroke gets thinner as the thing it outlines gets smaller. scale: pixels per metre at 1080 lines.
float inkSize(float scale) { return clamp(pow(max(scale, 1.) / 1500., .42), .40, 1.15); }

// Half the width of a stroke in pixels. noise is in -1..1.
float strokeHalf(float width, float weight, float size, float noise) {
    return width * weight * size * max(0., 1. + 1.1 * noise);
}
float strokeCover(float halfWidth, float distance) {
    return halfWidth > .12 ? clamp(halfWidth - distance + .5, 0., 1.) : 0.;
}
// A stroke recovered from a blurred one-sample line of height v. Its peak is 1 on the line itself.
float strokeStep(float v, float sigma, float width, float size, float noise) {
    if (v < .02)
        return 0.;
    float distance = sigma * sqrt(max(0., -2. * log(min(1., v))));
    float halfWidth = strokeHalf(width * .92, min(1., v * 1.6), size, noise);
    return clamp(halfWidth - distance + .5, 0., 1.);
}
// Two blurred masks and the distance to the border where they are equal.
float borderDistance(float a, float b, float sigma) {
    float e = clamp(a - b, 0., .999);
    return sigma * 1.2533 * e * (1. + .35 * e * e * e);
}

// A smooth lighting value pulled to its sign, so that one more blur leaves a single calm curve.
float toneSign(float s, float edge) { return clamp((s - edge) * 14., -1., 1.); }
float toneCover(float s, float slope) { return clamp(.5 + s / max(1e-4, slope), 0., 1.); }
vec3 toneColor(vec3 light, vec3 shade, vec3 deep, float lit, float open) {
    return mix(deep, mix(shade, light, lit), open);
}

// q: coverage of the same body at a point moved towards the rim light.
float rimCover(float q, float sigma) { return clamp((.5 - q) * sigma * 2.6 + .5, 0., 1.); }
float rimWidth(float width, float facing, float noise) {
    return width * clamp((facing + .05) * 1.9, 0., 1.) * (1. + .55 * noise);
}

float mistAmount(float depth, float density, float start) {
    return 1. - exp(-max(0., depth - start) * density);
}
vec3 screenOver(vec3 a, vec3 b) { return 1. - (1. - min(a, vec3(1.))) * (1. - b); }

// Smooth noise in -1..1 on a lattice of whole numbers.
float inkHash(ivec3 p) {
    uvec3 q = uvec3(p) * uvec3(1597334677u, 3812015801u, 2798796415u);
    uint n = (q.x ^ q.y ^ q.z) * 1597334677u;
    return float(n >> 8) / 8388607.5 - 1.;
}
float inkNoise(vec2 p, int seed) {
    ivec2 i = ivec2(floor(p));
    vec2 f = p - vec2(i);
    f = f * f * (3. - 2. * f);
    return mix(mix(inkHash(ivec3(i, seed)), inkHash(ivec3(i + ivec2(1, 0), seed)), f.x),
               mix(inkHash(ivec3(i + ivec2(0, 1), seed)), inkHash(ivec3(i + ivec2(1, 1), seed)), f.x), f.y);
}
