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
layout(rgba16ui, binding = 0) writeonly uniform uimage2D fields; // bit 15: a step in depth
layout(rg32ui, binding = 1) writeonly uniform uimage2D tones;    // tone and rim, field and scale

bool lit(sampler2D map, vec2 at, ivec2 o, float depth) {
    return texelFetch(map, clamp(ivec2(floor(at)) + o, ivec2(0), textureSize(map, 0) - 1), 0).r <= depth;
}
float shadowIn(sampler2D map, vec4 box, vec3 p, vec3 n) {
    float texel = 2. * box.w / sunX.w;
    vec3 q = p + n * texel * 1.6 + key.xyz * texel * 1.2, d = q - box.xyz;
    vec2 at = (vec2(dot(d, sunX.xyz), dot(d, sunY.xyz)) / box.w * .5 + .5) * sunX.w - .5, f = fract(at);
    float depth = (dot(q, key.xyz) - mapSpan.x) / (mapSpan.y - mapSpan.x);
    return mix(mix(float(lit(map, at, ivec2(0), depth)), float(lit(map, at, ivec2(1, 0), depth)), f.x),
               mix(float(lit(map, at, ivec2(0, 1), depth)), float(lit(map, at, ivec2(1), depth)), f.x), f.y);
}
float light(vec3 p, vec3 n) {
    vec3 d = p - mapNear.xyz;
    if (max(abs(dot(d, sunX.xyz)), abs(dot(d, sunY.xyz))) < mapNear.w * .985)
        return shadowIn(nearMap, mapNear, p, n);
    d = p - mapFar.xyz;
    if (max(abs(dot(d, sunX.xyz)), abs(dot(d, sunY.xyz))) < mapFar.w * .985)
        return shadowIn(farMap, mapFar, p, n);
    return 1.;
}
uint fieldAt(vec2 s) { return s.x > 0. ? face[int(s.x) - 1].w : 0u; }
// Depth of the plane of a triangle at any sample.
float planeAt(float id, ivec2 sample_) {
    uvec4 f = face[int(id) - 1];
    Point a = point[f.x], b = point[f.y], d = point[f.z];
    vec2 u = vec2(b.at - a.at) / UNIT, v = vec2(d.at - a.at) / UNIT, r = vec2(sampleAt(sample_) - a.at) / UNIT;
    float area = u.x * v.y - v.x * u.y;
    float q = a.q + ((b.q - a.q) * (r.x * v.y - v.x * r.y) + (d.q - a.q) * (u.x * r.y - r.x * u.y)) / area;
    return 1. / max(q, 1e-6);
}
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
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = ivec2(size.xy);
    if (any(greaterThanEqual(p, extent)))
        return;
    uvec4 found = uvec4(0u);
    vec3 value[4];
    uint jumps = 0u;
    for (int i = 0; i < 4; ++i) {
        ivec2 c = 2 * p + ivec2(i & 1, i >> 1);
        vec2 s = texelFetch(seen, c, 0).rg;
        value[i] = vec3(1., 0., 0.);
        if (s.x <= 0.)
            continue;
        uvec4 f = face[int(s.x) - 1];
        found[i] = f.w;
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
        Vertex A = vertex[f.x], B = vertex[f.y], D = vertex[f.z];
        vec3 at = A.a.xyz * w.x + B.a.xyz * w.y + D.a.xyz * w.z;
        vec3 n = vec3(A.a.w, A.b.xy) * w.x + vec3(B.a.w, B.b.xy) * w.y + vec3(D.a.w, D.b.xy) * w.z;
        // Seen from behind, a leaf or a scarf shows its other side. The plane of the triangle decides,
        // since a smooth normal leans away from the eye along every outline.
        vec3 plane = cross(B.a.xyz - A.a.xyz, D.a.xyz - A.a.xyz);
        if (dot(n, n) < 1e-10)
            n = plane; // a mesh without normals
        n *= inversesqrt(dot(n, n) + 1e-24);
        if (dot(plane, eye.xyz - at) * dot(plane, n) < 0.)
            n = -n;
        float tone = dot(n, key.xyz);
        if (rimColor.w > 0. && tone > -.35 && ink[f.w].more.y < .5)
            tone = mix(-.35, tone, light(at, n));
        value[i] = vec3(tone, dot(n, rim.xyz), eye.w * s.y);
        if (all(greaterThan(c, ivec2(1))) && all(lessThan(c, 2 * extent - 3)) &&
            (stepTo(c, ivec2(1, 0), s, f.w) || stepTo(c, ivec2(0, 1), s, f.w)))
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
    vec3 sum = vec3(0.);
    for (int i = 0; i < 4; ++i)
        if (found[i] == found[best])
            sum += value[i] / float(most);
    imageStore(tones, p, uvec4(packSnorm2x16(sum.xy), found[best] | (packHalf2x16(vec2(sum.z, 0.)) << 16), 0u, 0u));
    imageStore(fields, p, found | (((uvec4(jumps) >> uvec4(0, 1, 2, 3)) & 1u) << 15));
}
