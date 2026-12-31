// SPDX-License-Identifier: MIT
// Two things that hang on a body: strokes that were drawn on the skin, and the light around an eye
// or around anything else that shines by itself, such as a lens.
layout(binding = 0) uniform sampler2D seen;
#ifdef EYE
layout(location = 0) uniform vec4 iris;  // place, radius in metres
layout(location = 1) uniform vec4 tint;  // colour, strength
layout(location = 2) uniform float wide; // how open the eye is
layout(location = 3) uniform int fields[12]; // paint that lets this light out
layout(binding = 1) uniform usampler2D painted;
#ifdef VERTEX_PASS
layout(location = 0) out vec2 at;
layout(location = 1) flat out float strength;
void main() {
    vec3 d = iris.xyz - eye.xyz;
    float z = dot(d, ahead.xyz), radius = iris.w / max(z, 1e-3) * eye.w;
    vec2 middle = vec2(dot(d, right.xyz), -dot(d, up.xyz)) / max(z, 1e-3) * eye.w;
#ifdef BLUSH
    strength = radius;
    at = (vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2. - 1.) * 2.4;
    gl_Position = z < .05 ? vec4(2., 2., 0., 1.) : vec4((aim.xy + middle + at * radius) * 2. / size.xy - 1., 0., 1.);
    return;
#endif
    int shown = 0;
    for (int i = 0; i < 49; ++i) {
        ivec2 p = ivec2(2. * (middle + (vec2(i % 7, i / 7) - 3.) * .33 * radius + aim.xy));
        if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, 2 * ivec2(size.xy))))
            continue;
        int f = int(texelFetch(painted, p, 0).r & 32767u);
        bool lit = false;
        for (int j = 0; j < 12; ++j)
            lit = lit || f == fields[j];
        shown += int(f > 0 && lit);
    }
    // The square holds a circle, and lids always hide a part of the iris.
    float part = float(shown) / 49. * 1.27 / (.3 * clamp(wide, .35, 1.));
    float open = wide * min(1., part), u = size.w;
    strength = (.2 + .4 * min(1., pow(11. * u / max(radius, 1e-3), 1.5))) * min(1., open * 1.4) * tint.w;
    at = (vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2. - 1.) * 2.6;
    vec2 p = middle + at * max(2.6 * radius + 6. * u, 16. * u);
    gl_Position = z < .05 || open < .05 ? vec4(2., 2., 0., 1.) : vec4((aim.xy + p) * 2. / size.xy - 1., 0., 1.);
}
#else
layout(location = 0) in vec2 at;
layout(location = 1) flat in float strength;
layout(location = 0) out vec4 color;
#ifdef BLUSH
// Only skin takes it, with a soft border towards hair and lips. Here `strength` is the radius in pixels.
void main() {
    int skin = 0;
    float apart = max(1., .0234 * strength);
    for (int i = 0; i < 36; ++i) {
        ivec2 p = ivec2(floor(2. * gl_FragCoord.xy + (vec2(i % 6, i / 6) - 2.5) * apart));
        if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, 2 * ivec2(size.xy))))
            continue;
        int f = int(texelFetch(painted, p, 0).r & 32767u);
        bool lit = false;
        for (int j = 0; j < 4; ++j)
            lit = lit || f == fields[j];
        skin += int(f > 0 && lit);
    }
    color = vec4(tint.rgb * tint.w * exp(-at.x * at.x - at.y * at.y / .5184) * float(skin) / 36., 0.);
}
#else
void main() { color = vec4(tint.rgb * strength * exp(-1.6 * dot(at, at)) * smoothstep(2.6, 2., length(at)), 0.); }
#endif
#endif
#else
struct Pen { vec4 a, b, more; }; // place and half width at both ends, then cover and slack
layout(std430, binding = 0) readonly buffer Pens { Pen pen[]; };
#ifdef VERTEX_PASS
layout(location = 0) out vec2 at;
layout(location = 1) flat out vec4 ends;
layout(location = 2) flat out vec4 shape; // half widths, cover, slack
layout(location = 3) flat out vec2 depth;
void main() {
    Pen p = pen[gl_VertexID / 6];
    int n = gl_VertexID % 6;
    vec2 corner = vec2(n == 1 || n == 2 || n == 4, n == 2 || n == 4 || n == 5);
    vec3 a = p.a.xyz - eye.xyz, b = p.b.xyz - eye.xyz;
    depth = vec2(dot(a, ahead.xyz), dot(b, ahead.xyz));
    gl_Position = vec4(2., 2., 0., 1.);
    at = vec2(0.);
    ends = vec4(0.);
    shape = vec4(vec2(p.a.w, p.b.w) * 2. * size.w, p.more.xy);
    if (min(depth.x, depth.y) < size.z || max(shape.x, shape.y) <= .02)
        return;
    vec2 A = 2. * aim.xy + 2. * eye.w * vec2(dot(a, right.xyz), -dot(a, up.xyz)) / depth.x;
    vec2 B = 2. * aim.xy + 2. * eye.w * vec2(dot(b, right.xyz), -dot(b, up.xyz)) / depth.y;
    ends = vec4(A, B);
    vec2 d = B - A;
    d = dot(d, d) > 1e-8 ? normalize(d) : vec2(1., 0.);
    float m = max(shape.x, shape.y) + 1.5;
    at = mix(A - d * m, B + d * m, corner.x) + vec2(-d.y, d.x) * m * (corner.y * 2. - 1.);
    gl_Position = vec4(at / size.xy - 1., 0., 1.);
}
#else
layout(location = 0) in vec2 at;
layout(location = 1) flat in vec4 ends;
layout(location = 2) flat in vec4 shape;
layout(location = 3) flat in vec2 depth;
layout(location = 0) out float cover;
void main() {
    vec2 d = ends.zw - ends.xy;
    float t = clamp(dot(at - ends.xy, d) / max(dot(d, d), 1e-6), 0., 1.);
    float apart = length(at - ends.xy - d * t), half_ = mix(shape.x, shape.y, t);
    float surface = texelFetch(seen, ivec2(gl_FragCoord.xy), 0).g;
    if (surface <= 0. || 1. / surface < mix(depth.x, depth.y, t) - shape.w)
        discard;
    cover = shape.z * clamp(half_ - apart + .5, 0., 1.) * min(1., half_ * 2.);
}
#endif
#endif
