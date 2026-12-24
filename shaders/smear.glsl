// SPDX-License-Identifier: MIT
// A shutter of N phases leaves N separate copies of a fast bright edge.
// Convolve with the drift over exactly one gap: the copies join into the
// streak a continuously open shutter records, and the exposure stays the same.
layout(local_size_x = 8, local_size_y = 8) in;
#ifdef UNPARK
layout(rgba32ui, binding = 3) readonly uniform uimage2D parkedA;
layout(rgba32ui, binding = 5) readonly uniform uimage2D parkedB;
layout(rgba16f, binding = 7) writeonly uniform image2D nearSum;
layout(rgba16f, binding = 6) writeonly uniform image2D farSum;
layout(rgba16f, binding = 0) writeonly uniform image2D spread;
layout(rgba16f, binding = 1) writeonly uniform image2D topSum;
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(ip, imageSize(nearSum)))) return;
    uvec4 a = imageLoad(parkedA, ip), b = imageLoad(parkedB, ip);
    imageStore(nearSum, ip, vec4(unpackHalf2x16(a.x), unpackHalf2x16(a.y)));
    imageStore(farSum, ip, vec4(unpackHalf2x16(a.z), unpackHalf2x16(a.w)));
    imageStore(spread, ip, vec4(unpackHalf2x16(b.x), unpackHalf2x16(b.y)));
    imageStore(topSum, ip, vec4(unpackHalf2x16(b.z), unpackHalf2x16(b.w)));
}
#elif defined(TILES)
layout(binding = 13) uniform sampler2D motion;
layout(rgba16f, binding = 7) writeonly uniform image2D tiles;
#ifdef DEPTH_LAYERS
layout(binding = 23) uniform sampler2D motionNear;
#endif
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy), size = textureSize(motion, 0);
    if (any(greaterThanEqual(at, imageSize(tiles)))) return;
    int edge = max(8, size.x / 120);
    vec2 best = vec2(0.), front = vec2(0.);
    for (int j = 0; j < edge; j += 2)
        for (int i = 0; i < edge; i += 2) {
            ivec2 q = at * edge + ivec2(i, j);
            if (any(greaterThanEqual(q, size))) continue;
            vec2 v = texelFetch(motion, q, 0).xy;
            if (dot(v, v) > dot(best, best)) best = v;
#ifdef DEPTH_LAYERS
            v = texelFetch(motionNear, q, 0).xy;
            if (dot(v, v) > dot(front, front)) front = v;
#endif
        }
    imageStore(tiles, at, vec4(best, front));
}
#else
layout(binding = 6) uniform sampler2D total;
layout(binding = 13) uniform sampler2D motion;
layout(binding = 14) uniform sampler2D tiles;
layout(rgba32f, binding = 6) writeonly uniform image2D result;
layout(GUIDE_FORMAT, binding = 2) uniform image2D guide;
#ifdef DEPTH_LAYERS
// The depth layers move along. They wait, packed, in two idle 128 bit images.
layout(binding = 18) uniform sampler2D nearSum;
layout(binding = 19) uniform sampler2D farSum;
layout(binding = 20) uniform sampler2D spread;
layout(binding = 24) uniform sampler2D topSum;
layout(binding = 23) uniform sampler2D motionNear;
layout(rgba32ui, binding = 3) writeonly uniform uimage2D parkedA;
layout(rgba32ui, binding = 5) writeonly uniform uimage2D parkedB;
void park(ivec2 ip, vec4 n, vec4 f, vec4 g, vec4 s) {
    imageStore(parkedA, ip, uvec4(packHalf2x16(n.xy), packHalf2x16(n.zw), packHalf2x16(f.xy), packHalf2x16(f.zw)));
    imageStore(parkedB, ip, uvec4(packHalf2x16(s.xy), packHalf2x16(s.zw), packHalf2x16(g.xy), packHalf2x16(g.zw)));
}
#endif
float reaches(vec2 v, float distance) { return smoothstep(-1., 1., .5 * length(v) + .5 - distance); }
// Interleaved gradient noise, fixed in the frame.
float jitter(ivec2 ip) { return fract(52.9829189 * fract(dot(vec2(ip), vec2(.06711056, .00583715)))); }
int tapsFor(float l) { return clamp(int(ceil(l / 1.5)), 3, 32); }
// The nearer of the two surfaces decides: a still thing in front
// neither spreads over the moving set nor receives it.
float share(vec4 m, vec4 own, float d) {
    return m.z < own.z * .98 ? reaches(m.xy, d) : m.z > own.z * 1.02 ? reaches(own.xy, d)
                                                : max(reaches(m.xy, d), reaches(own.xy, d));
}
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy), size = imageSize(result);
    if (any(greaterThanEqual(ip, size))) return;
    vec4 centre = texelFetch(total, ip, 0);
    int edge = max(8, size.x / 120);
    ivec2 lim = textureSize(tiles, 0) - 1;
    vec2 v = vec2(0.), front = vec2(0.);
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            vec4 t = texelFetch(tiles, clamp(ip / edge + ivec2(i, j), ivec2(0), lim), 0);
            if (dot(t.xy, t.xy) > dot(v, v)) v = t.xy;
            if (dot(t.zw, t.zw) > dot(front, front)) front = t.zw;
        }
    float l = length(v), spin = jitter(ip), cover = 0.;
    vec4 joined = centre;
    int taps = tapsFor(l);
#ifdef DEPTH_LAYERS
    // The near layer first, along its own drift; then the set behind it along
    // its own. The fourth channel holds squares: there the two changes add up.
    vec4 n0 = texelFetch(nearSum, ip, 0), f0 = texelFetch(farSum, ip, 0), g0 = texelFetch(topSum, ip, 0);
    vec4 n = n0, f = f0, g = g0, s0 = texelFetch(spread, ip, 0), s = s0;
    float lf = length(front), squares = 0.;
    if (lf >= 1.) {
        vec4 own = texelFetch(motionNear, ip, 0), ns = vec4(0.), gs = vec4(0.);
        float ss = 0., gr = 0., hold = 0., held = 0., as = 0.;
        int m = tapsFor(lf);
        for (int k = 0; k < m; ++k) {
            float u = (float(k) + spin) / float(m) - .5;
            ivec2 q = ivec2(floor(vec2(ip) + .5 + front * u));
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
            float w = share(texelFetch(motionNear, q, 0), own, abs(u) * lf);
            vec4 gq = texelFetch(topSum, q, 0);
            vec2 sq = texelFetch(spread, q, 0).xz;
            gs += w * gq;
            gr += w * sq.y;
            as += w * texelFetch(total, q, 0).a;
            hold += w;
            // Where a pane shines the drift is the pane's: what stands behind it stays.
            if (g0.a > 0. || gq.a > 0.) continue;
            ns += w * texelFetch(nearSum, q, 0);
            ss += w * sq.x;
            held += w;
        }
        float still = 1. - hold / float(m), kept = 1. - held / float(m);
        n = ns / float(m) + n0 * kept;
        s.x = ss / float(m) + s0.x * kept;
        g = gs / float(m) + g0 * still;
        s.z = gr / float(m) + s0.z * still;
        squares = as / float(m) + centre.a * (still - 1.);
    }
    if (l >= 1.) {
        vec4 own = texelFetch(motion, ip, 0), sum = vec4(0.), fs = vec4(0.);
        float ss = 0.;
        for (int k = 0; k < taps; ++k) {
            float u = (float(k) + spin) / float(taps) - .5;
            ivec2 q = ivec2(floor(vec2(ip) + .5 + v * u));
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
            float w = share(texelFetch(motion, q, 0), own, abs(u) * l);
            sum += w * (texelFetch(total, q, 0) - vec4(texelFetch(nearSum, q, 0).rgb + texelFetch(topSum, q, 0).rgb, 0.));
            fs += w * texelFetch(farSum, q, 0);
            ss += w * texelFetch(spread, q, 0).y;
            cover += w;
        }
        float still = 1. - cover / float(taps);
        joined = sum / float(taps) + (centre - vec4(n0.rgb + g0.rgb, 0.)) * still + vec4(n.rgb + g.rgb, 0.);
        f = fs / float(taps) + f0 * still;
        s.y = ss / float(taps) + s0.y * still;
    } else joined.rgb += n.rgb - n0.rgb + g.rgb - g0.rgb;
    joined.a = max(0., joined.a + squares);
    imageStore(result, ip, joined);
    park(ip, n, f, g, s);
    if (l < 1.) return;
#else
    if (l < 1.) {
        imageStore(result, ip, centre);
        return;
    }
    vec4 own = texelFetch(motion, ip, 0), sum = vec4(0.);
    for (int k = 0; k < taps; ++k) {
        float u = (float(k) + spin) / float(taps) - .5;
        ivec2 q = ivec2(floor(vec2(ip) + .5 + v * u));
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
        float w = share(texelFetch(motion, q, 0), own, abs(u) * l);
        sum += w * texelFetch(total, q, 0);
        cover += w;
    }
    imageStore(result, ip, sum / float(taps) + centre * (1. - cover / float(taps)));
#endif
    // The albedo guide holds the separate copies too. Let go of it here.
    float loose = smoothstep(1.5, 5., l) * min(1., cover / float(taps) * 2.);
    vec4 paint = imageLoad(guide, ip);
    imageStore(guide, ip, vec4(mix(paint.rgb, vec3(1.), loose), paint.a));
}
#endif
