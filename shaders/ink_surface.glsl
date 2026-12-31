// SPDX-License-Identifier: MIT
// Reads the doubled map and keeps, for every output pixel, the fields of its four samples, the steps in
// depth between them, and one lighting value for the field that covers most of the pixel.
layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, binding = 0) readonly buffer Points { Point point[]; };
layout(std430, binding = 1) readonly buffer Faces { uvec4 face[]; };
layout(std430, binding = 2) readonly buffer Vertices { Vertex vertex[]; };
layout(std430, binding = 3) readonly buffer Inks { Ink ink[]; };
layout(binding = 0) uniform sampler2D seen;
layout(binding = 1) uniform sampler2D nearMap;
layout(binding = 2) uniform sampler2D farMap;
#ifdef PAINTED
layout(std430, binding = 4) readonly buffer Lamps { Lamp lamp[]; };
layout(std430, binding = 5) readonly buffer Marks { Mark mark[]; };
layout(binding = 3) uniform usampler2D painted;
layout(binding = 4) uniform usampler2D nearBody;
layout(binding = 5) uniform usampler2D farBody;
layout(std430, binding = 8) readonly buffer Earlier { Point earlier[]; };
layout(binding = 6) uniform usampler2D shown; // the frame before: paint, light, deep light, strokes
layout(r32ui, binding = 6) writeonly uniform uimage2D was; // a unit of its own, see ink_islands.glsl
// What the frame before showed of this place: 1, then light, deep light and strokes as in `shown`. 0 for nothing.
uint before(uvec4 f, vec3 w, uint field) {
    Point a = earlier[f.x], b = earlier[f.y], d = earlier[f.z];
    if (min(a.q, min(b.q, d.q)) <= 0.)
        return 0u;
    w *= vec3(a.q, b.q, d.q);
    ivec2 at = ivec2(floor((vec2(a.at) * w.x + vec2(b.at) * w.y + vec2(d.at) * w.z) / (w.x + w.y + w.z) / (2. * UNIT)));
    uint found = 0u, stroke = 0u, name = uint(trait[field].edge.w);
    int nearest = 99;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            ivec2 q = at + ivec2(x, y);
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, ivec2(size.xy))))
                continue;
            uint v = texelFetch(shown, q, 0).r;
            stroke = max(stroke, v >> 25 & 31u);
            if ((v & 32767u) == name && x * x + y * y < nearest) {
                nearest = x * x + y * y;
                found = 1u | (v >> 15 & 1023u) << 1;
            }
        }
    return found == 0u ? 0u : found | stroke << 11;
}
uint own = 0u; // a surface takes no shadow from its own body
bool lit(sampler2D map, usampler2D bodies, vec2 at, ivec2 o, float depth) {
    ivec2 p = clamp(ivec2(floor(at)) + o, ivec2(0), textureSize(map, 0) - 1);
    return texelFetch(map, p, 0).r <= depth || (own > 0u && texelFetch(bodies, p, 0).r == own);
}
#define LIT(o) lit(map, bodies, at, o, depth)
#define BODIES usampler2D bodies,
#define NEAR nearMap, nearBody
#define FAR farMap, farBody
#else
#define LIT(o) lit(map, at, o, depth)
#define BODIES
#define NEAR nearMap
#define FAR farMap
#endif
layout(rgba16ui, binding = 0) writeonly uniform uimage2D fields; // bit 15: a step in depth
layout(rg32ui, binding = 1) writeonly uniform uimage2D tones;    // tone and rim, field and scale

bool lit(sampler2D map, vec2 at, ivec2 o, float depth) {
    return texelFetch(map, clamp(ivec2(floor(at)) + o, ivec2(0), textureSize(map, 0) - 1), 0).r <= depth;
}
float shadowIn(sampler2D map, BODIES vec4 box, vec3 p, vec3 n) {
    float texel = 2. * box.w / sunX.w;
    vec3 q = p + n * texel * 1.6 + key.xyz * texel * 1.2, d = q - box.xyz;
    vec2 at = (vec2(dot(d, sunX.xyz), dot(d, sunY.xyz)) / box.w * .5 + .5) * sunX.w - .5, f = fract(at);
    float depth = (dot(q, key.xyz) - mapSpan.x) / (mapSpan.y - mapSpan.x);
    return mix(mix(float(LIT(ivec2(0))), float(LIT(ivec2(1, 0))), f.x),
               mix(float(LIT(ivec2(0, 1))), float(LIT(ivec2(1))), f.x), f.y);
}
float light(vec3 p, vec3 n) {
    vec3 d = p - mapNear.xyz;
    if (max(abs(dot(d, sunX.xyz)), abs(dot(d, sunY.xyz))) < mapNear.w * .985)
        return shadowIn(NEAR, mapNear, p, n);
    d = p - mapFar.xyz;
    if (max(abs(dot(d, sunX.xyz)), abs(dot(d, sunY.xyz))) < mapFar.w * .985)
        return shadowIn(FAR, mapFar, p, n);
    return 1.;
}
#ifndef PAINTED
uint fieldAt(vec2 s) { return s.x > 0. ? face[int(s.x) - 1].w : 0u; }
#endif
// Depth of the plane of a triangle at any sample.
float planeAt(float id, ivec2 sample_) {
    uvec4 f = face[int(id) - 1];
    Point a = point[f.x], b = point[f.y], d = point[f.z];
    vec2 u = vec2(b.at - a.at) / UNIT, v = vec2(d.at - a.at) / UNIT, r = vec2(sampleAt(sample_) - a.at) / UNIT;
    float area = u.x * v.y - v.x * u.y;
    float q = a.q + ((b.q - a.q) * (r.x * v.y - v.x * r.y) + (d.q - a.q) * (u.x * r.y - r.x * u.y)) / area;
    return 1. / max(q, 1e-6);
}
#ifdef PAINTED
vec3 restAt(float id, ivec2 sample_) {
    uvec4 f = face[int(id) - 1];
    Point a = point[f.x], b = point[f.y], d = point[f.z];
    vec2 u = vec2(b.at - a.at) / UNIT, v = vec2(d.at - a.at) / UNIT, r = vec2(sampleAt(sample_) - a.at) / UNIT;
    float area = u.x * v.y - v.x * u.y;
    vec2 w = vec2(r.x * v.y - v.x * r.y, u.x * r.y - r.x * u.y) / area;
    return mark[f.x].rest * (1. - w.x - w.y) + mark[f.y].rest * w.x + mark[f.z].rest * w.y;
}
float apart(ivec2 p, ivec2 o) { return dot(vec2(sampleAt(p + o) - sampleAt(p)), vec2(o)) / UNIT; }
// The same step as below, with what a record adds: places without strokes, reliefs that ask for a deeper
// step, and hands. Fingers that touch lie in one plane, and only the body at rest tells them apart.
bool stepTo(ivec2 p, ivec2 o, vec2 s, uint look) {
    vec2 t = texelFetch(seen, p + o, 0).rg;
    uint other = texelFetch(painted, p + o, 0).r;
    // The mark that forbids a stroke counts on this side only: a mouth has none, the jaw beside a neck has.
    if (t.x <= 0. || t.x == s.x || ((look ^ other) & 32767u) != 0u || (look & 32768u) != 0u)
        return false;
    uint mine = face[int(s.x) - 1].w, theirs = face[int(t.x) - 1].w;
    if (max(trait[mine & 32767u].feel.z, trait[theirs & 32767u].feel.z) > 1e6)
        return false; // a brow hovers over the skin, and a view may have painted skin on it
    uint part = mine >> 16 & 255u, beside = theirs >> 16 & 255u;
    float z = 1. / s.y, far = 1. / t.y, wide = 3.5 * z / (2. * eye.w);
    vec3 rest = restAt(s.x, p);
    if (part > 0u && beside > 0u && max(part, beside) < 15u) {
        bool palm = part == beside || (part & 7u) == 1u || (beside & 7u) == 1u;
        if (distance(rest, restAt(t.x, p + o)) > max(palm ? .013 : .0045, wide))
            return true;
    }
    Trait own_ = trait[look & 32767u];
    float least = max(sunY.w * own_.feel.z, z * .0002);
    if (rest.z > own_.span.x && rest.z < own_.span.y)
        least *= own_.span.w;
    if (abs(far - z) < least)
        return false;
    // The step has to stand out from the slopes on both sides of it. The samples do not lie evenly, some
    // are eight times closer than others, so what counts is the change over a distance.
    vec2 before = texelFetch(seen, p - o, 0).rg, after = texelFetch(seen, p + 2 * o, 0).rg;
    float slope = max(before.x > 0. ? abs(1. / before.y - z) / apart(p - o, o) : 0.,
                      after.x > 0. ? abs(1. / after.y - far) / apart(p + o, o) : 0.);
    return abs(far - z) > 2.5 * slope * apart(p, o);
}
#else
bool stepTo(ivec2 p, ivec2 o, vec2 s, uint field) {
    vec2 t = texelFetch(seen, p + o, 0).rg;
    if (t.x <= 0. || t.x == s.x)
        return false;
    // The step that counts grows with the distance, and never falls below the rounding of the depth.
    float z = 1. / s.y, far = 1. / t.y, least = max(sunY.w * max(1., .2 * z), z * .0002);
    if (abs(far - z) < least || fieldAt(t) != field)
        return false;
    // A steep surface also changes depth fast. There, one of the two planes foretells the other sample.
    return abs(planeAt(s.x, p + o) - far) > least && abs(planeAt(t.x, p) - z) > least;
}
#endif
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = ivec2(size.xy);
    if (any(greaterThanEqual(p, extent)))
        return;
    uvec4 found = uvec4(0u);
    vec3 value[4];
    uint jumps = 0u;
#ifdef PAINTED
    uvec4 faces_[4];
    vec3 shares[4];
    uint past = 0u;
    int looked = -1;
#endif
    for (int i = 0; i < 4; ++i) {
        ivec2 c = 2 * p + ivec2(i & 1, i >> 1);
        vec2 s = texelFetch(seen, c, 0).rg;
        value[i] = vec3(1., 0., 0.);
        if (s.x <= 0.)
            continue;
        uvec4 f = face[int(s.x) - 1];
#ifdef PAINTED
        uint look = texelFetch(painted, c, 0).r;
        found[i] = look & 32767u;
        Trait trait_ = trait[found[i]];
        Lamp lamp_ = lamp[trait_.kin.y];
        vec3 toKey = lamp_.key.xyz, toRim = lamp_.rim.xyz;
#else
        uint look = f.w;
        found[i] = f.w;
        vec3 toKey = key.xyz, toRim = rim.xyz;
#endif
        Point a = point[f.x], b = point[f.y], d = point[f.z];
        vec2 u = vec2(b.at - a.at) / UNIT, v = vec2(d.at - a.at) / UNIT;
        vec2 r = vec2(sampleAt(c) - a.at) / UNIT;
        float area = u.x * v.y - v.x * u.y;
        vec3 w;
        w.y = (r.x * v.y - v.x * r.y) / area;
        w.z = (u.x * r.y - r.x * u.y) / area;
        w.x = 1. - w.y - w.z;
        w *= vec3(a.q, b.q, d.q);
        w /= w.x + w.y + w.z;
#ifdef PAINTED
        faces_[i] = f;
        shares[i] = w;
        if (zenith.w > 1.5 && looked < 0) {
            past = before(f, w, found[i]);
            looked = i;
        }
#endif
        Vertex A = vertex[f.x], B = vertex[f.y], D = vertex[f.z];
        vec3 at = A.a.xyz * w.x + B.a.xyz * w.y + D.a.xyz * w.z;
        vec3 n = vec3(A.a.w, A.b.xy) * w.x + vec3(B.a.w, B.b.xy) * w.y + vec3(D.a.w, D.b.xy) * w.z;
        vec3 plane = cross(B.a.xyz - A.a.xyz, D.a.xyz - A.a.xyz);
        if (dot(n, n) < 1e-10)
            n = plane; // a mesh without normals
        n *= inversesqrt(dot(n, n) + 1e-24);
#ifndef PAINTED
        // Seen from behind, a leaf or a scarf shows its other side. The plane of the triangle decides,
        // since a smooth normal leans away from the eye along every outline. A record was painted with its
        // normals as they are: the inside of a collar stays dark there.
        if (dot(plane, eye.xyz - at) * dot(plane, n) < 0.)
            n = -n;
#endif
#ifdef PAINTED
        if (lamp_.bulb.w > 0.)
            toKey = normalize(lamp_.bulb.xyz - at);
#endif
        float tone = dot(n, toKey);
#ifdef PAINTED
        own = (f.w >> 16 & 255u) > 15u ? f.w >> 16 & 255u : 0u;
        if (rimColor.w * lamp_.key.w > 0. && tone > -.35 && ink[found[i]].more.y < .5)
            tone = mix(-.35, tone, light(at, n));
        if ((look >> 16 & 255u) > 0u)
            tone = (float(look >> 16 & 255u) - 1.) / 126.5 - 1.; // the hand of the painter knows better
        else if (trait_.feel.w > -5.)
            tone = trait_.feel.w;
#else
        if (rimColor.w > 0. && tone > -.35 && ink[f.w].more.y < .5)
            tone = mix(-.35, tone, light(at, n));
#endif
        value[i] = vec3(tone, dot(n, toRim), eye.w * s.y);
        if (all(greaterThan(c, ivec2(1))) && all(lessThan(c, 2 * extent - 3)) &&
            (stepTo(c, ivec2(1, 0), s, look) || stepTo(c, ivec2(0, 1), s, look)))
            jumps |= 1u << i;
    }
    int best = 0, most = 0;
    for (int i = 0; i < 4; ++i) {
        int same = 0;
        for (int j = 0; j < 4; ++j)
            same += int(found[i] == found[j]);
        if (same > most || (same == most && value[i].z > value[best].z)) {
            most = same;
            best = i;
        }
    }
#ifdef PAINTED
    if (zenith.w > .5) {
        if (looked >= 0 && found[best] != found[looked])
            past = found[best] == 0u ? 0u : before(faces_[best], shares[best], found[best]);
        imageStore(was, p, uvec4(past));
    }
#endif
    vec3 sum = vec3(0.);
    for (int i = 0; i < 4; ++i)
        if (found[i] == found[best])
            sum += value[i] / float(most);
    imageStore(tones, p, uvec4(packSnorm2x16(sum.xy), found[best] | (packHalf2x16(vec2(sum.z, 0.)) << 16), 0u, 0u));
    imageStore(fields, p, found | (((uvec4(jumps) >> uvec4(0, 1, 2, 3)) & 1u) << 15));
}
