// SPDX-License-Identifier: MIT
// Changes of the finished set: a blur, a dark and soft surround, a red that gives way to the hero.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D source;
layout(binding = 1) uniform sampler2D depth;
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(location = 0) uniform int kind;  // 0 blur rows, 1 blur columns, 2 dim, 3 calm the reds, 4 a spot of light or dark
layout(location = 1) uniform vec4 tint; // colour, amount
layout(location = 2) uniform vec4 at;   // sigma in pixels, the centre in frame widths, or that and a radius in pixels
layout(location = 3) uniform vec4 plane; // only what lies beyond it
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = ivec2(size.xy);
    if (any(greaterThanEqual(p, extent)))
        return;
    vec3 c = texelFetch(source, p, 0).rgb;
    if (kind < 2) {
        int r = int(ceil(3. * at.x));
        vec3 sum = vec3(0.);
        float total = 0.;
        for (int i = -r; i <= r; ++i) {
            float g = exp(-.5 * float(i * i) / (at.x * at.x));
            sum += g * texelFetch(source, clamp(p + (kind == 0 ? ivec2(i, 0) : ivec2(0, i)), ivec2(0), extent - 1), 0).rgb;
            total += g;
        }
        c = sum / total;
    } else if (kind == 2) {
        vec2 d = ((vec2(p) + .5) / size.xy - at.xy) * vec2(1.5, 1.2);
        float open = clamp(1.15 - .75 * length(d), .35, 1.);
        c *= (1. - tint.w * (1. - tint.rgb)) * (1. - tint.w + tint.w * open);
    } else if (kind == 4) {
        vec2 q = (vec2(p) + .5 - at.xy) / at.z;
        float d = dot(q, q), wide = exp(-1.25 * d), near_ = exp(-3.6 * d);
        if (tint.w > 0.) {
            c = 1. - (1. - clamp(c * (1. + 1.7 * tint.w * wide), 0., 1.)) * (1. - tint.rgb * .55 * tint.w * near_);
            float m = max(c.r, max(c.g, c.b)); // bright paint comes close to white and keeps its hue
            if (m > .78)
                c *= (.78 + .22 * (1. - exp((.78 - m) / .22))) / m;
        } else
            c *= 1. + .8 * max(-1., tint.w) * wide;
    } else {
        vec2 q = (vec2(p) + .5 - .5 * size.xy) / eye.w;
        float d = texelFetch(depth, p, 0).r;
        vec3 there = eye.xyz + (ahead.xyz + right.xyz * q.x - up.xyz * q.y) * size.z / max(d, 1e-9);
        float m = d > 0. && dot(there, plane.xyz) > plane.w ? clamp((c.r - 1.6 * c.g) / .2, 0., 1.) * tint.w : 0.;
        c = c * (1. - m) + tint.rgb * m * .42;
    }
    imageStore(dest, p, vec4(c, 1.));
}
