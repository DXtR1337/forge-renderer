// SPDX-License-Identifier: MIT
// A shutter of N phases leaves N separate copies of a fast bright edge.
// Convolve with the drift over exactly one gap: the copies join into the
// streak a continuously open shutter records, and the exposure stays the same.
layout(local_size_x = 8, local_size_y = 8) in;
#ifdef TILES
layout(binding = 13) uniform sampler2D motion;
layout(rgba16f, binding = 7) writeonly uniform image2D tiles;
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
        }
    imageStore(tiles, at, vec4(best, front));
}
#else
layout(binding = 6) uniform sampler2D total;
layout(binding = 13) uniform sampler2D motion;
layout(binding = 14) uniform sampler2D tiles;
layout(rgba32f, binding = 6) writeonly uniform image2D result;
layout(GUIDE_FORMAT, binding = 2) uniform image2D guide;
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
    // The albedo guide holds the separate copies too. Let go of it here.
    float loose = smoothstep(1.5, 5., l) * min(1., cover / float(taps) * 2.);
    vec4 paint = imageLoad(guide, ip);
    imageStore(guide, ip, vec4(mix(paint.rgb, vec3(1.), loose), paint.a));
}
#endif
