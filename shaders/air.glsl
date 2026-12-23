// SPDX-License-Identifier: MIT
// Add the quarter-resolution light in the air to the developed negative.
// Joint bilateral: only samples whose march ended near this pixel's depth.
layout(local_size_x = 8, local_size_y = 8) in;
layout(rgba16f, binding = 0) uniform image2D target;
layout(binding = 7) uniform sampler2D geometry;
layout(binding = 17) uniform sampler2D airMap;
layout(location = 0) uniform float reach;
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
    vec4 c = imageLoad(target, ip);
    imageStore(target, ip, vec4(c.rgb + add, c.a));
}
