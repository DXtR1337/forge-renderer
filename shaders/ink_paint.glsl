// SPDX-License-Identifier: MIT
// Reads the painted maps of a recorded drawing on the doubled map. One map follows the UV of the mesh, one
// is wrapped around the head and holds the face of this moment, and views were painted from cameras.
layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, binding = 0) readonly buffer Points { Point point[]; };
layout(std430, binding = 1) readonly buffer Faces { uvec4 face[]; };
layout(std430, binding = 2) readonly buffer Vertices { Vertex vertex[]; };
struct View { vec4 right, down, ahead, reach; }; // reach: nearest depth, its range, map
layout(std430, binding = 3) readonly buffer Views { View view[]; };
layout(std430, binding = 5) readonly buffer Marks { Mark mark[]; };
layout(std430, binding = 6) readonly buffer Sheets { vec4 sheet[]; }; // width and height of each map
layout(binding = 0) uniform sampler2D seen;
layout(binding = 1) uniform usampler2DArray maps;
layout(binding = 2) uniform sampler2D pens;
layout(r32ui, binding = 0) writeonly uniform uimage2D painted; // field, bit 15: no stroke from depth, tone, stroke
layout(r8ui, binding = 1) writeonly uniform uimage2D heads;    // 1 the head, 2 the front of the face, 4 skin

struct Paint { uint name; bool bare; float tone, stroke; }; // tone above 1: none
// Sixteen texels under a smooth bell vote for the field, so an enlarged map keeps round borders. With a
// range of depths only the texels that saw this place count, and `share` says how many did.
Paint look(uint map, vec2 at, float depth, vec2 reach, out float share) {
    ivec2 extent = ivec2(sheet[map].xy);
    vec2 p = at - .5, f = fract(p), g = 1. - f;
    ivec2 i = ivec2(floor(p));
    vec2 bell[4];
    bell[0] = g * g * g / 6.;
    bell[1] = (4. - 6. * f * f + 3. * f * f * f) / 6.;
    bell[2] = (4. - 6. * g * g + 3. * g * g * g) / 6.;
    bell[3] = f * f * f / 6.;
    uint id[16];
    float sum[16], bare = 0., tone = 0., toned = 0., stroke = 0.;
    int used = 0;
    share = 0.;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            uvec4 t = texelFetch(maps, ivec3(clamp(i + ivec2(x, y) - 1, ivec2(0), extent - 1), int(map)), 0);
            float w = bell[x].x * bell[y].y;
            if (reach.y > 0. && t.a < 255u &&
                (t.a == 0u || abs(reach.x + (float(t.a) - 1.) / 253. * reach.y - depth) > .012 + .02 * reach.y))
                continue;
            share += w;
            uint name = t.r & 127u;
            int k = 0;
            while (k < used && id[k] != name)
                ++k;
            if (k == used) {
                id[used] = name;
                sum[used++] = 0.;
            }
            sum[k] += w;
            bare += w * float(t.r >> 7);
            stroke += w * float(t.b) / 255.;
            if (t.g > 0u) {
                tone += w * ((float(t.g) - 1.) / 98. - 1.25);
                toned += w;
            }
        }
    if (share <= 0.)
        return Paint(0u, false, 9., 0.);
    int best = 0;
    for (int k = 1; k < used; ++k)
        if (sum[k] > sum[best])
            best = k;
    return Paint(id[best], bare > .5 * share, toned > .5 * share ? tone / toned : 9., stroke / share);
}
void main() {
    ivec2 c = ivec2(gl_GlobalInvocationID.xy), extent = 2 * ivec2(size.xy);
    if (any(greaterThanEqual(c, extent)))
        return;
    vec2 s = texelFetch(seen, c, 0).rg;
    if (s.x <= 0.) {
        imageStore(painted, c, uvec4(0u));
        imageStore(heads, c, uvec4(0u));
        return;
    }
    uvec4 f = face[int(s.x) - 1];
    uint field = f.w & 32767u;
    Trait t = trait[field];
    Paint p = Paint(0u, false, 9., 0.);
    uint head = f.w >> 24 & 1u;
    if (t.map.x + t.map.y + t.map.w > 0u) {
        Point a = point[f.x], b = point[f.y], d = point[f.z];
        vec2 u = vec2(b.at - a.at) / UNIT, v = vec2(d.at - a.at) / UNIT, r = vec2(sampleAt(c) - a.at) / UNIT;
        float area = u.x * v.y - v.x * u.y;
        vec3 w = vec3(0., (r.x * v.y - v.x * r.y) / area, (u.x * r.y - r.x * u.y) / area);
        w.x = 1. - w.y - w.z;
        w *= vec3(a.q, b.q, d.q);
        w /= w.x + w.y + w.z;
        float front = mark[f.x].rest.y * w.x + mark[f.y].rest.y * w.y + mark[f.z].rest.y * w.z;
        if (head > 0u && front < t.edge.x)
            head |= 2u;
        float share;
        if (t.map.x > 0u) {
            vec2 uv = vertex[f.x].b.zw * w.x + vertex[f.y].b.zw * w.y + vertex[f.z].b.zw * w.z;
            p = look(t.map.x - 1u, (uv - floor(uv)) * sheet[t.map.x - 1u].xy, 0., vec2(0.), share);
        }
        uvec3 over = uvec3(mark[f.x].over, mark[f.y].over, mark[f.z].over);
        if (t.map.y > 0u && over.x > 0u && over.y > 0u && over.z > 0u) {
            vec2 uv = unpackUnorm2x16(over.x) * w.x + unpackUnorm2x16(over.y) * w.y + unpackUnorm2x16(over.z) * w.z;
            Paint q = look(t.map.y - 1u, uv * sheet[t.map.y - 1u].xy, 0., vec2(0.), share);
            q.name = q.name > 0u ? q.name : p.name;
            p = q;
        }
        vec4 place = vec4(vertex[f.x].a.xyz * w.x + vertex[f.y].a.xyz * w.y + vertex[f.z].a.xyz * w.z, 1.);
        for (uint k = t.map.w & 65535u, end = k + (t.map.w >> 16); k < end; ++k) {
            float depth = dot(view[k].ahead, place);
            uint map = uint(view[k].reach.z);
            vec2 at = vec2(dot(view[k].right, place), dot(view[k].down, place)) / depth;
            if (depth <= 0. || any(lessThan(at, vec2(.5))) || any(greaterThan(at, sheet[map].xy - .5)))
                continue;
            Paint q = look(map, at, depth, view[k].reach.xy, share);
            if (share < .35 || (q.name == 0u && q.tone > 8. && q.stroke <= 0.))
                continue; // not seen from there, or seen and left alone
            // A view that names a field holds the finished drawing of this place, strokes included.
            p = q.name > 0u ? Paint(q.name, q.bare, q.tone < 8. ? q.tone : p.tone, q.stroke)
                            : Paint(p.name, p.bare, q.tone < 8. ? q.tone : p.tone, max(p.stroke, q.stroke));
            break;
        }
        if (p.name > 0u)
            field = t.map.z + p.name - 1u;
    }
    if (trait[field].edge.z > 0.)
        head |= 4u;
    imageStore(heads, c, uvec4(head));
    float stroke = max(p.stroke, texelFetch(pens, c, 0).r);
    uint tone = p.tone > 8. ? 0u : uint(clamp((p.tone + 1.) * 126.5 + 1.5, 1., 255.));
    imageStore(painted, c, uvec4(field | uint(p.bare) << 15 | tone << 16 | uint(stroke * 255. + .5) << 24));
}
