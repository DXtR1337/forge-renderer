// SPDX-License-Identifier: MIT
// How far the near layer (x) and the top one (y) spread, per tile: the widest residual circle in
// the tile, then carried to every tile that circle can touch.
layout(local_size_x = 8, local_size_y = 8) in;
#if defined(SORT)
// A wide circle right beside a narrow one: one filtered tap would read both
// with the mean of their radii and smear the narrow one's colour. The wide one
// moves to the top layer. First the marks, from untouched sums, then the move.
layout(location = 0) uniform int moving;
layout(r8, binding = 3) uniform image2D marks;
layout(rgba16f, binding = 5) uniform image2D topSum;
layout(rgba16f, binding = 6) uniform image2D nearSum;
layout(rgba16f, binding = 7) uniform image2D spread;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy), size = imageSize(nearSum);
    if (any(greaterThanEqual(at, size))) return;
    if (moving != 0 && imageLoad(marks, at).x < .5) return;
    vec4 n = imageLoad(nearSum, at), s = imageLoad(spread, at);
    if (moving != 0) {
        imageStore(topSum, at, imageLoad(topSum, at) + n);
        imageStore(nearSum, at, vec4(0.));
        imageStore(spread, at, vec4(0., s.y, s.z + s.x, s.w));
        return;
    }
    float own = n.a > 1e-4 ? .45 * s.x / n.a : 0., mark = 0.;
    if (own > .5)
        for (int k = 0; k < 9; ++k) {
            ivec2 q = clamp(at + ivec2(k % 3, k / 3) - 1, ivec2(0), size - 1);
            float a = imageLoad(nearSum, q).a;
            if (a > 1e-4 && imageLoad(spread, q).x < own * a) mark = 1.;
        }
    imageStore(marks, at, vec4(mark));
}
#elif defined(SHRINK)
// Next mip level of the layers. In the far one a texel that would average a
// nearly sharp edge with the wide circles behind it keeps only the wide ones.
// In the near one the wide circles move to the top layer: nothing is lost, and
// no light gets a radius that belongs to something else.
layout(binding = 18) uniform sampler2D nearSum;
layout(binding = 24) uniform sampler2D topSum;
layout(rgba16f, binding = 3) writeonly uniform image2D nearOut;
layout(rgba16f, binding = 5) writeonly uniform image2D topOut;
layout(binding = 19) uniform sampler2D farSum;
layout(binding = 20) uniform sampler2D spread;
layout(rgba16f, binding = 6) writeonly uniform image2D farOut;
layout(rgba16f, binding = 7) writeonly uniform image2D spreadOut;
layout(location = 0) uniform int level;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy), top = textureSize(farSum, level - 1) - 1;
    if (any(greaterThanEqual(at, imageSize(farOut)))) return;
    vec4 f[4], n[4], s[4];
    float widest = 0., least = 1e6;
    vec4 near = vec4(0.), upper = vec4(0.);
    for (int i = 0; i < 4; ++i) {
        ivec2 q = min(at * 2 + ivec2(i & 1, i >> 1), top);
        f[i] = texelFetch(farSum, q, level - 1);
        s[i] = texelFetch(spread, q, level - 1);
        if (f[i].a > 1e-4) widest = max(widest, s[i].y / f[i].a);
        n[i] = texelFetch(nearSum, q, level - 1);
        upper += .25 * texelFetch(topSum, q, level - 1);
    }
    // The neighbours count too: the lens filters between texels.
    for (int k = 0; k < 16; ++k) {
        ivec2 q = clamp(at * 2 + ivec2(k & 3, k >> 2) - 1, ivec2(0), top);
        float a = texelFetch(nearSum, q, level - 1).a;
        if (a > 1e-4) least = min(least, texelFetch(spread, q, level - 1).x / a);
    }
    vec4 sum = vec4(0.);
    vec4 r = vec4(0.);
    for (int i = 0; i < 4; ++i) {
        float w = f[i].a > 1e-4 ? smoothstep(.4, .75, s[i].y / (f[i].a * widest)) : 0.;
        sum += .25 * w * f[i];
        bool above = n[i].a > 1e-4 && .45 * s[i].x > n[i].a * least;
        if (above) upper += .25 * n[i];
        else near += .25 * n[i];
        r += .25 * vec4(above ? 0. : s[i].x, w * s[i].y, s[i].z + (above ? s[i].x : 0.), 0.);
    }
    imageStore(farOut, at, sum);
    imageStore(nearOut, at, near);
    imageStore(topOut, at, upper);
    imageStore(spreadOut, at, r);
}
#else
layout(rgba16f, binding = 7) writeonly uniform image2D reach;
layout(location = 0) uniform vec4 scaleAndEdge;
#ifdef DILATE
layout(binding = 21) uniform sampler2D tiles;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy), size = imageSize(reach);
    if (any(greaterThanEqual(at, size))) return;
    vec2 best = vec2(0.);
    float least = 1e6;
    for (int j = -6; j <= 6; ++j)
        for (int i = -6; i <= 6; ++i) {
            ivec2 q = at + ivec2(i, j);
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
            // One tile of slack: the map is read with bilinear filtering.
            vec3 tile = texelFetch(tiles, q, 0).xyz;
            vec2 r = tile.xy;
            float gap = length(vec2(max(abs(ivec2(i, j)) - 2, 0))) * scaleAndEdge.y;
            best = max(best, r * step(vec2(gap), r));
            if (r.x > 0. && gap < best.x + scaleAndEdge.y) least = min(least, tile.z);
        }
    // Wide and narrow circles side by side: the mip levels keep them apart.
    if (least < .5 * best.x) best.y = max(best.x, best.y);
    imageStore(reach, at, vec4(best, 0., 0.));
}
#else
layout(binding = 18) uniform sampler2D nearSum;
layout(binding = 20) uniform sampler2D spread;
layout(binding = 24) uniform sampler2D topSum;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy), size = textureSize(nearSum, 0);
    if (any(greaterThanEqual(at, imageSize(reach)))) return;
    int edge = int(scaleAndEdge.y);
    vec2 best = vec2(0.);
    float least = 1e6;
    for (int j = 0; j < edge; ++j)
        for (int i = 0; i < edge; ++i) {
            ivec2 q = at * edge + ivec2(i, j);
            if (any(greaterThanEqual(q, size))) continue;
            vec2 s = texelFetch(spread, q, 0).xz;
            if (s.x > 0.) {
                float r = s.x / max(texelFetch(nearSum, q, 0).a, 1e-4);
                best.x = max(best.x, r);
                least = min(least, r);
            }
            if (s.y > 0.) best.y = max(best.y, s.y / max(texelFetch(topSum, q, 0).a, 1e-4));
        }
    imageStore(reach, at, vec4(best, least, 0.) * scaleAndEdge.x);
}
#endif
#endif
