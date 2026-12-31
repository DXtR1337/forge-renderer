// SPDX-License-Identifier: MIT
// A pane of glass before a recorded drawing: mist, drops that run down, their trails and a streak of light.
struct Mark { vec4 a, b, c, at; }; // `at`: its box in pixels, the corner at the top left and the other one
#if defined(MARKS)
layout(std430, binding = 13) readonly buffer Marks { Mark marks[]; };
#ifdef VERTEX_PASS
layout(location = 0) flat out ivec2 which;
layout(location = 0) uniform vec2 extent;
void main() {
    vec4 box = marks[gl_InstanceID].at;
    vec2 p = mix(box.xy, box.zw, vec2(gl_VertexID & 1, gl_VertexID >> 1));
    which = ivec2(gl_InstanceID, 0);
    gl_Position = vec4(p / extent * 2. - 1., 0., 1.);
}
#else
layout(location = 0) flat in ivec2 which;
layout(location = 0) out vec4 light_;
void main() {
    Mark m = marks[which.x];
#ifdef DROPS
    // Drops are one field. Where two of them touch, their edges flow together.
    vec2 e = gl_FragCoord.xy - m.a.xy, q = vec2(dot(m.b.xy, e), dot(m.b.zw, e)) / m.a.z;
    if (q.y > 0.) { // the upper half is drawn out while it runs
        q.y /= m.c.w;
        q.x *= 1. + .55 * q.y * q.y * (m.c.w - 1.);
    }
    float turn = atan(q.y, q.x), uneven = 1. + m.c.x * sin(2. * turn + m.c.y) + .05 * sin(3. * turn + m.c.z);
    float d = dot(q, q) / (uneven * uneven);
    if (d >= 1.82)
        discard;
    float w = 1. - d / 1.82;
    w *= w;
    light_ = vec4(w, w * q, w * m.a.w);
#else
    // A piece of a trail: from, to; radius, strength, how fast it ends; 1 for a finger, 0 for a drop.
    vec2 way = m.a.zw - m.a.xy, e = gl_FragCoord.xy - m.a.xy;
    float t = clamp(dot(e, way) / (dot(way, way) + 1e-6), 0., 1.);
    float v = clamp((m.b.x - length(e - t * way)) * m.b.z + .5, 0., 1.);
    light_ = m.b.w > 0. ? vec4(0., v * v * (3. - 2. * v) * m.b.y, 0., 0.) : vec4(v * m.b.y, 0., 0., 0.);
#endif
}
#endif
#else
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D source;
layout(binding = 1) uniform sampler2D soft;   // the same picture, small and blurred, or the plate
layout(binding = 2) uniform sampler2D depth;  // of the set
layout(binding = 3) uniform sampler2D seen;   // the doubled map of the figures
layout(binding = 4) uniform sampler2D trails;
layout(binding = 5) uniform sampler2D noise;
layout(binding = 6) uniform sampler2D field;  // of the drops, or for the plate the map of its scratches
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(std430, binding = 14) readonly buffer Edges { vec4 edges[]; };   // of the openings, in pixels
layout(std430, binding = 15) readonly buffer Breaths { vec4 breaths[]; }; // place, radius, strength
layout(location = 0) uniform int kind;   // 0 a quarter of the size, 1 the plate behind the drops, 2 the drops
layout(location = 1) uniform vec4 at;    // the origin of the pane, number of edges
layout(location = 2) uniform vec4 across; // its axes, number of breaths
layout(location = 3) uniform vec4 upward; // and strength of the drops
layout(location = 4) uniform vec4 box;   // left, right, bottom, top
layout(location = 5) uniform vec4 look;  // mist, streak, where the streak stands, how bright the world in a drop is
layout(location = 6) uniform vec4 tone;
layout(location = 7) uniform vec4 mistColor;
layout(location = 8) uniform vec4 warm;
layout(location = 9) uniform vec4 cold;
layout(location = 10) uniform vec4 scratch; // where its map lies in the frame, from 0 to 1
layout(location = 11) uniform float ground; // how bright ground glass is
float folded(float t) { return 511. - abs(mod(t + 51100., 1022.) - 511.); }
float rise(float a, float b, float x) { return smoothstep(a, b, x); }
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = imageSize(dest);
    if (any(greaterThanEqual(p, extent)))
        return;
    if (kind == 0) {
        vec3 sum = vec3(0.);
        for (int i = 0; i < 4; ++i)
            sum += clamp(textureLod(source, (4. * vec2(p) + 1. + 2. * vec2(i & 1, i >> 1)) / vec2(textureSize(source, 0)), 0.).rgb, 0., 1.);
        imageStore(dest, p, vec4(sum / 4., 1.));
        return;
    }
    vec4 before = texelFetch(source, p, 0);
    if (kind == 1) {
        // Where on the pane the pixel looks, in metres.
        vec2 q = (vec2(p) + .5 - aim.xy) / eye.w, here = vec2(p) + .5;
        vec3 way = ahead.xyz + right.xyz * q.x - up.xyz * q.y, normal = cross(across.xyz, upward.xyz);
        float far = dot(at.xyz - eye.xyz, normal) / dot(way, normal), open = 0.;
        vec2 on = vec2(dot(eye.xyz + way * far - at.xyz, across.xyz), dot(eye.xyz + way * far - at.xyz, upward.xyz));
        if (far > .05) {
            bool inside = false;
            float close = 1e9;
            for (int i = 0; i < int(at.w); ++i) {
                vec2 a = edges[i].xy, b = edges[i].zw, d = b - a, e = here - a;
                close = min(close, length(e - d * clamp(dot(e, d) / (dot(d, d) + 1e-9), 0., 1.)));
                if ((a.y > here.y) != (b.y > here.y) && e.x < d.x * e.y / d.y)
                    inside = !inside;
            }
            open = clamp((inside ? close : -close) + .5, 0., 1.);
            float wall = texelFetch(depth, p, 0).r;
            if (wall > 0. && size.z / wall <= far - .035)
                open = 0.;
            float hidden = 0.;
            for (int i = 0; i < 4; ++i) {
                vec2 s = texelFetch(seen, 2 * p + ivec2(i & 1, i >> 1), 0).rg;
                hidden += s.x > 0. && s.y * far > 1.001 ? .25 : 0.;
            }
            open *= 1. - hidden;
        }
        vec3 c = clamp(before.rgb, 0., 1.) * tone.rgb;
        float high = clamp((on.y - box.z) / (box.w - box.z), 0., 1.);
        float n = textureLod(noise, (vec2(folded(on.x * 230.), folded(on.y * 230.)) + .5) / 512., 0.).r;
        vec2 wiped = texelFetch(trails, p, 0).rg;
        float mist = clamp(look.x * (.55 + .75 * pow(1. - high, 1.6)) * (.70 + .75 * (n - .35)), 0., 1.);
        for (int i = 0; i < int(across.w); ++i) {
            vec4 b = breaths[i];
            float d = length((on - b.xy) / (b.z * vec2(1., .82)));
            mist = max(mist, rise(0., .42, b.w * 1.15 - pow(d, 1.5) * .80 - (n - .5) * .55) * min(1., b.w * 1.6) * .92);
        }
        mist *= (1. - .90 * wiped.x) * (1. - wiped.y);
        vec3 far_ = textureLod(soft, here / vec2(extent), 0.).rgb;
        far_ = far_ * .72 + mistColor.rgb * (.16 + .55 * (far_.r + far_.g + far_.b) / 3.);
        c = mix(c, far_, mist);
        if (look.y > 0.) { // two slanting bands with one sharp edge
            float along = (on.x - .5 * (box.x + box.y) - look.z) / (box.y - box.x) * 1.9 - (on.y - box.z) / (box.w - box.z) * .62;
            along = fract(along + .31);
            float band = clamp((along - .10) / .006, 0., 1.) * clamp((.31 - along) / .16, 0., 1.) * .9 +
                         clamp((along - .345) / .004, 0., 1.) * clamp((.385 - along) / .004, 0., 1.) * .65;
            c = 1. - (1. - clamp(c, 0., 1.)) * (1. - band * look.y * (.55 + .45 * high) * (1. - .35 * mist) * cold.rgb);
        }
        vec2 s = scratch.z > 0. ? (here / vec2(extent) - scratch.xy) / scratch.zw : vec2(-1.);
        if (all(greaterThan(s, vec2(0.))) && all(lessThan(s, vec2(1.)))) {
            vec3 m = textureLod(field, s, 0.).rgb, around = mix(textureLod(soft, here / vec2(extent), 0.).rgb * tone.rgb, far_, mist);
            vec3 milk = min(vec3(.93), (.26 * around + .74 * vec3(211., 219., 221.) / 255. * (.50 + .46 * dot(around, vec3(1. / 3.)))) * ground);
            c = mix(c * (1. - m.g), milk, m.r);
            c = 1. - (1. - clamp(c, 0., 1.)) * (1. - m.b * warm.rgb);
        }
        imageStore(dest, p, vec4(c, open));
        return;
    }
    vec4 plate = texelFetch(soft, p, 0), f = texelFetch(field, p, 0);
    vec3 o = plate.rgb;
    if (f.x > .02 && plate.a > 0.) {
        // Each drop shows the world behind it upside down and smaller, dark above and bright below.
        vec3 q = f.yzw / max(f.x, 1e-4);
        ivec2 most = extent - 1;
        vec2 slope = .5 * vec2(texelFetch(field, min(p + ivec2(1, 0), most), 0).x - texelFetch(field, max(p - ivec2(1, 0), ivec2(0)), 0).x,
                               texelFetch(field, min(p + ivec2(0, 1), most), 0).x - texelFetch(field, max(p - ivec2(0, 1), ivec2(0)), 0).x);
        float steep = length(slope), cover = clamp((f.x - .203) / max(steep, .018) + .5, 0., 1.) * clamp(q.z / 1.1, 0., 1.);
        if (cover > 0.) {
            float out_ = length(q.xy);
            vec3 w = textureLod(soft, (vec2(p) + .5 + vec2(-q.x, q.y) * 2.7 * q.z) / vec2(extent), 0.).rgb * (1. + .35 * look.w);
            w *= 1. - rise(.05, .95, q.y) * .62 * rise(.25, .8, out_);
            float sickle = rise(.46, .72, out_) * rise(.10, .62, -q.y + .18 * q.x) * .72;
            w = 1. - (1. - clamp(w, 0., 1.)) * (1. - sickle * mix(cold.rgb, warm.rgb, .45));
            float glint = clamp(1.4 - length((q.xy - vec2(-.34, .36)) / vec2(.21, .15)), 0., 1.) * clamp((q.z - 1.8) / 1.5, 0., 1.) * .92;
            w = mix(w, warm.rgb, glint);
            float line = clamp(1. - abs(f.x - .235) / max(steep * 1.1, .02), 0., 1.) * clamp((q.z - 2.2) / 3., 0., 1.) *
                         (.30 + .35 * rise(-.2, .7, q.y));
            w = mix(w, vec3(11., 18., 34.) / 255., line);
            o = mix(o, w, cover * upward.w);
        }
    }
    imageStore(dest, p, vec4(mix(before.rgb, o, plate.a), before.a));
}
#endif
