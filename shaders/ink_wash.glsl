// SPDX-License-Identifier: MIT
// Changes of the finished set: a blur, a dark and soft surround, a red that gives way to the hero.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D source;
layout(binding = 1) uniform sampler2D depth;
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(location = 0) uniform int kind;  // 0 blur rows, 1 blur columns, 2 dim, 3 calm the reds, 4 a spot of light or dark, 5 a beam in the air,
                                       // 6 a shadow, 7 light through a picture, 8 a lamp, 9 a mirror, 10 a band of light, 11 a pool of light
layout(location = 1) uniform vec4 tint; // colour, amount
layout(location = 2) uniform vec4 at;   // sigma in pixels, the centre in frame widths, or that and a radius in pixels
layout(location = 3) uniform vec4 plane; // only what lies beyond it, or where a beam starts
layout(location = 4) uniform vec3 end;   // where it ends; `at` has its radii in metres
layout(location = 5) uniform vec4 lens[6]; // two corners of the box of a band; the shape of a pool; for a map see InkCast: eye and scale; right, up, ahead with middle and reach; corner, whole; grows, nearest, fades, level
layout(binding = 2) uniform sampler2D cover;
layout(binding = 3) uniform sampler2D far_;
vec3 bend(vec3 c, float from) { // bright paint comes close to white and keeps its hue
    float m = max(c.r, max(c.g, c.b));
    return m > from ? c * (from + (1. - from) * (1. - exp((from - m) / (1. - from)))) / m : c;
}
vec3 placeOf(ivec2 p, float d) {
    vec2 q = (vec2(p) + .5 - aim.xy) / eye.w;
    return eye.xyz + (ahead.xyz + right.xyz * q.x - up.xyz * q.y) * size.z / d;
}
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
            c = bend(c, .78);
        } else
            c *= 1. + .8 * max(-1., tint.w) * wide;
    } else if (kind == 5) {
        vec3 a = plane.xyz - eye.xyz, b = end - eye.xyz;
        float za = dot(a, ahead.xyz), zb = dot(b, ahead.xyz);
        vec2 from = vec2(dot(a, right.xyz), -dot(a, up.xyz)) / za * eye.w, to = vec2(dot(b, right.xyz), -dot(b, up.xyz)) / zb * eye.w;
        vec2 way = to - from, d = vec2(p) - aim.xy - from;
        float long_ = length(way);
        if (long_ >= 8.) {
            way /= long_;
            float t = dot(d, way) / long_, s = clamp(t, 0., 1.), radius = mix(at.x / za, at.y / zb, s) * eye.w;
            float m = clamp((1. - abs(dot(d, vec2(-way.y, way.x))) / max(radius, 1.)) * 2.2, 0., 1.) * clamp(t * 30., 0., 1.) *
                      clamp((1.02 - t) * 9., 0., 1.) * (1. - .62 * s), wall = texelFetch(depth, p, 0).r;
            if (wall > 0. && size.z / wall <= .93 / mix(1. / za, 1. / zb, s))
                m = 0.;
            c = 1. - (1. - clamp(c, 0., 1.)) * (1. - m * tint.w * tint.rgb);
        }
    } else if (kind == 6 || kind == 7) {
        float d = texelFetch(depth, p, 0).r;
        if (d > 0.) {
            vec3 w = placeOf(p, d) - lens[0].xyz;
            float away = dot(w, lens[3].xyz);
            vec2 q = vec2(dot(w, lens[1].xyz), -dot(w, lens[2].xyz)) * lens[0].w / away + vec2(lens[1].w, lens[2].w) - .5;
            bool inside = all(greaterThanEqual(q, vec2(0.))) && all(lessThan(q, lens[4].zw - 1.));
            ivec2 i = ivec2(floor(q)), last = textureSize(cover, 0) - 1, k = i - ivec2(lens[4].xy);
            bool kept = inside && all(greaterThanEqual(k, ivec2(0))) && all(lessThan(k, last));
            vec4 m = vec4(0.);
            if (kept) {
                vec2 f = q - vec2(i);
                m = mix(mix(texelFetch(cover, k, 0), texelFetch(cover, k + ivec2(1, 0), 0), f.x),
                        mix(texelFetch(cover, k + ivec2(0, 1), 0), texelFetch(cover, k + ivec2(1, 1), 0), f.x), f.y);
            }
            float share = m.r;
            if (kind == 6) { // softer, the farther the wall is from what stands before the lamp
                float stands = kept ? texelFetch(far_, k, 0).r * lens[3].w : 0.;
                float l = clamp((away - stands) * lens[5].x, 0., 1.999);
                int n = int(l);
                share = away < .05 || stands <= 0. || away < stands + .04 ? 0. : mix(m[n], m[n + 1], l - float(n));
            } else if (lens[5].z > 0.)
                share *= clamp((lens[5].z - away) / (.25 * lens[5].z), 0., 1.);
            if (away >= lens[5].y && (lens[5].w <= 0. || abs(dot(w, vec3(0., 0., 1.)) + lens[0].z - lens[5].w) < .02)) {
                c *= mix(end, tint.rgb, share);
                if (lens[5].w > 0.)
                    c = bend(c, .78);
            }
        }
    } else if (kind == 9) { // `far_` is what the camera behind the glass saw, `lens` where the glass faces
        float d = texelFetch(depth, p, 0).r, near_ = d;
        bool pane = lens[0].w >= 0., here;
        if (pane) { // the glass itself left no depth, what stands behind it did
            vec3 way = placeOf(p, size.z) - eye.xyz;
            float z = dot(plane.xyz - eye.xyz, lens[0].xyz) / dot(way, lens[0].xyz);
            here = z > size.z && size.z / max(d, 1e-9) > z - plane.w;
            near_ = size.z / z;
        }
        vec3 w = placeOf(p, max(near_, 1e-9)) - plane.xyz;
        if (!pane)
            here = d > 0. && abs(dot(w, lens[0].xyz)) < plane.w;
        vec2 q = vec2(dot(w, end) - at.x, at.w - w.z) / vec2(at.y - at.x, at.w - at.z);
        if (here && all(greaterThan(q, vec2(0.))) && all(lessThan(q, vec2(1.)))) {
            vec4 seen_ = texelFetch(far_, ivec2(extent.x - 1 - p.x, p.y), 0);
            float share = textureLod(cover, q, 0.).r * tint.w;
            c = c * (1. - share * (pane ? seen_.a * lens[0].w : 1.)) + seen_.rgb * tint.rgb * share;
        }
    } else if (kind == 8) {
        float d = texelFetch(depth, p, 0).r, m = 0.;
        if (d > 0.) {
            vec3 w = placeOf(p, d) - plane.xyz;
            float q = dot(w, w) / (at.x * at.x);
            m = 1. / (1. + 2.2 * q + 2.8 * q * q);
        }
        c *= mix(end, tint.rgb, m);
    } else if (kind == 10) {
        float d = texelFetch(depth, p, 0).r;
        vec3 w = placeOf(p, max(d, 1e-9));
        if (d > 0. && all(greaterThan(w, lens[0].xyz)) && all(lessThan(w, lens[1].xyz))) {
            float m = clamp((dot(w, plane.xyz) - plane.w) / (2. * at.z) + .5, 0., 1.);
            c *= mix(end, tint.rgb, m * m * (3. - 2. * m));
        }
        c = bend(c, tint.w);
    } else if (kind == 11) { // around a place on the floor, out of a door, or on whatever is far
        float d = texelFetch(depth, p, 0).r, m;
        vec3 w = placeOf(p, max(d, 1e-9));
        vec4 a = lens[0], b = lens[1];
        if (plane.w == 2.)
            m = clamp((a.x - d / size.z) / a.y, 0., 1.);
        else if (plane.w == 0.)
            m = d > 0. && w.z < b.x ? 1. / (1. + exp(min((length(w.xy - a.xy) - a.z) / a.w, 60.))) : 0.;
        else {
            float q = clamp(a.y - w.y, 0., 9.);
            m = d > 0. && abs(w.z) < .2 ? clamp((q - .02) / .2, 0., 1.) * exp(-q / b.y) /
                                              (1. + exp(min((abs(w.x - a.x) - a.z - q * a.w) / b.x, 60.)))
                                        : 0.;
        }
        c = c * mix(end, tint.rgb, m) + plane.xyz * m;
    } else {
        vec2 q = (vec2(p) + .5 - aim.xy) / eye.w;
        float d = texelFetch(depth, p, 0).r;
        vec3 there = eye.xyz + (ahead.xyz + right.xyz * q.x - up.xyz * q.y) * size.z / max(d, 1e-9);
        float m = d > 0. && dot(there, plane.xyz) > plane.w ? clamp((c.r - 1.6 * c.g) / .2, 0., 1.) * tint.w : 0.;
        c = c * (1. - m) + tint.rgb * m * .42;
    }
    imageStore(dest, p, vec4(c, 1.));
}
