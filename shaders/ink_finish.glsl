// SPDX-License-Identifier: MIT
// A soft glow around bright paint, a vignette, the grain of the paper, then eight bits.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D drawn;
layout(binding = 1) uniform sampler2D glow;
#ifdef GLOW
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(location = 0) uniform int step_; // 0 pick bright paint, 1 rows, 2 columns
layout(location = 1) uniform float bright; // where the glow starts
#ifdef PAINTED
layout(location = 2) uniform float wide; // of the blur, in pixels of the small picture at 1080 lines
#endif
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = imageSize(dest);
    if (any(greaterThanEqual(p, extent)))
        return;
    vec3 sum = vec3(0.);
    if (step_ == 0) {
        ivec2 last = textureSize(drawn, 0) - 1;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                vec3 c = clamp(texelFetch(drawn, min(4 * p + ivec2(x, y), last), 0).rgb, 0., 1.);
#ifdef PAINTED
                sum += c * clamp((max(c.r, max(c.g, c.b)) - bright) / (1.001 - bright), 0., 1.);
#else
                sum += c * clamp((max(c.r, max(c.g, c.b)) - bright) / .181, 0., 1.);
#endif
            }
        imageStore(dest, p, vec4(sum / 16., 1.));
        return;
    }
#ifdef PAINTED
    float sigma = wide * size.w, total = 0.;
    int r = int(ceil(4. * sigma));
#else
    float sigma = 7. * size.w, total = 0.;
    int r = int(ceil(2.5 * sigma));
#endif
    for (int j = -r; j <= r; ++j) {
        float g = exp(-.5 * float(j * j) / (sigma * sigma));
        sum += g * texelFetch(glow, clamp(p + (step_ == 1 ? ivec2(j, 0) : ivec2(0, j)), ivec2(0), extent - 1), 0).rgb;
        total += g;
    }
    imageStore(dest, p, vec4(sum / total, 1.));
}
#else
#ifndef OUTPUT_FORMAT
#define OUTPUT_FORMAT rgba8
#endif
layout(OUTPUT_FORMAT, binding = 0) writeonly uniform image2D dest;
#ifdef PAINTED
layout(binding = 2) uniform sampler2D halo; // a narrow glow. The other one is wide
layout(binding = 3) uniform sampler2D paper;
layout(location = 0) uniform ivec2 shift; // of the paper in this frame
#endif
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = ivec2(size.xy);
    if (any(greaterThanEqual(p, extent)))
        return;
    vec3 c = texelFetch(drawn, p, 0).rgb;
    if (any(isnan(c)) || any(isinf(c))) {
        imageStore(dest, p, vec4(0.)); // zero alpha stops the render with the position of the pixel
        return;
    }
    if (finish.x > 0.) {
        vec2 at = (vec2(p) + .5) / vec2(textureSize(glow, 0) * 4);
        vec3 light = textureLod(glow, at, 0.).rgb;
#ifdef PAINTED
        light = .55 * textureLod(halo, at, 0.).rgb + .45 * light;
#endif
        c = screenOver(max(c, 0.), clamp(light * finish.x, 0., 1.));
    }
    vec2 q = 2. * (vec2(p) + .5) / vec2(extent) - 1.;
    c *= 1. - finish.z * clamp(dot(q, q) * .6 - .25, 0., 1.);
    float level = clamp((c.r + c.g + c.b) / 3., 0., 1.);
#ifdef PAINTED
    float grain = texelFetch(paper, p + shift, 0).r;
#else
    float grain = .6 * inkNoise(vec2(p) / (1.15 * size.w), int(finish.w) * 7 + 1) + .4 * inkHash(ivec3(p, int(finish.w) * 7 + 3));
#endif
    c += finish.y * grain * (.3 + .95 * sqrt(level));
    imageStore(dest, p, vec4(clamp(c, 0., 1.), 1.));
}
#endif
