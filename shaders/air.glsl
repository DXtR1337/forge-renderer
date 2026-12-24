// SPDX-License-Identifier: MIT
// Add the quarter-resolution light in the air to the developed negative.
// Joint bilateral: only samples whose march ended near this pixel's depth.
layout(local_size_x = 8, local_size_y = 8) in;
#ifdef AIR_LENS
// The march sees every edge sharp, also of things the lens has melted away.
// Spread the light behind those by their own circles first. Things in front
// of the focus take what lies behind them; their coverage is known later.
layout(binding = 17) uniform sampler2D airMap;
layout(rgba16f, binding = 7) writeonly uniform image2D soft;
layout(std140, binding = 0) uniform StageBlock { vec4 lens[16]; };
float circle(float z, float width) { // radius in samples, negative in front
    return lens[2].w * (1. / max(lens[1].w, .0001) - 1. / max(z, .0001)) * width * lens[0].w / 36.;
}
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy), size = imageSize(soft);
    if (any(greaterThanEqual(ip, size))) return;
    vec4 own = texelFetch(airMap, ip, 0);
    float radius = circle(own.w, float(size.x)), R = clamp(abs(radius) + 1., 2., max(2., .045 * float(size.x)));
    if (abs(radius) < .2) { imageStore(soft, ip, own); return; }
    // Eight by eight samples with an odd stride meet every offset of the 4x4
    // ordered set equally often, so its pattern cancels here as well.
    int stride = 2 * int(ceil(max(0., R - 4.) / 8.)) + 1;
    vec4 sum = vec4(0.);
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 8; ++i) {
            ivec2 o = (ivec2(i, j) - 4) * stride + stride / 2, q = ip + o;
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
            vec4 s = texelFetch(airMap, q, 0);
            float r = circle(s.w, float(size.x)), d = length(vec2(o));
            float w = radius < 0. ? step(own.w * 1.2, s.w) * max(0., 1.2 * R + 2. - d)
                                  : clamp(min(r, radius) + 1.5 - d, 0., 1.) * step(0., r);
            sum += w * vec4(s.rgb, 1.);
        }
    vec3 light = sum.a > 0. ? mix(own.rgb, sum.rgb / sum.a, smoothstep(.2, .7, abs(radius))) : own.rgb;
    imageStore(soft, ip, vec4(light, own.w));
}
#else
layout(rgba16f, binding = 0) uniform image2D target;
layout(binding = 7) uniform sampler2D geometry;
layout(binding = 17) uniform sampler2D airMap;
layout(location = 0) uniform float reach;
layout(binding = 22) uniform sampler2D cover;
layout(location = 1) uniform float layered;
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy), size = imageSize(target);
    if (any(greaterThanEqual(ip, size))) return;
    float far = texelFetch(geometry, ip, 0).w;
    float z = min(far >= 511. ? reach : far, reach);
    vec2 f = (vec2(ip) + .5) / 4. - .5;
    ivec2 base = ivec2(floor(f)), lim = textureSize(airMap, 0) - 1;
    vec3 sum = vec3(0.);
    float wsum = 0.;
    vec3 nearest = vec3(0.);
    float best = 1e9;
    for (int j = -2; j <= 3; ++j)
        for (int i = -2; i <= 3; ++i) {
            ivec2 q = clamp(base + ivec2(i, j), ivec2(0), lim);
            vec4 s = texelFetch(airMap, q, 0);
            vec2 delta = vec2(base + ivec2(i, j)) - f;
            // A box four samples wide, softened by one: every offset of the ordered
            // set gets the same total weight wherever the window sits.
            vec2 side = clamp(vec2(2.5) - abs(delta), vec2(0.), vec2(1.));
            float spatial = side.x * side.y;
            float gap = abs(s.w - z) / (.04 * z + .05);
            float w = spatial * exp(-gap * gap);
            sum += s.rgb * w;
            wsum += w;
            if (gap < best) { best = gap; nearest = s.rgb; }
        }
    vec3 add = wsum > 1e-4 ? sum / wsum : nearest;
    float glow = dot(add, vec3(.2126, .7152, .0722));
    add *= glow / (glow + .022);
    if (layered > 0.) add *= 1. - texelFetch(cover, ip, 0).x;
    vec4 c = imageLoad(target, ip);
    imageStore(target, ip, vec4(c.rgb + add, c.a));
}
#endif
