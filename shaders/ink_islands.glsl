// SPDX-License-Identifier: MIT
// Removes specks of light inside shade and of shade inside light, as an animator would. Connected pixels
// of one field on one side of the tone form a patch, and one below the smallest size takes the other side.
// A patch that is most of what is visible of its field stays: a hand behind a curtain may be all shade.
layout(binding = 0) uniform usampler2D source;
layout(rg32ui, binding = 0) writeonly uniform uimage2D dest;
layout(std430, binding = 3) buffer Whole { int whole[]; };
layout(std430, binding = 4) buffer Side { uint side[]; };
layout(std430, binding = 6) readonly buffer Inks { Ink ink[]; };
layout(location = 0) uniform int step_; // 0 runs, 1 join, 2 count, 3 apply, 4 write
layout(location = 1) uniform int kind;  // 0 the whole field, 1 light, 2 deep shade
#ifdef PAINTED
// A record takes away the light patches first. Where they were, shade has grown, and only then its patches
// are measured: a lock of hair that is half light and half shade becomes one of them, and does not swap.
// Kinds 3 and 4 are that second look at 1 and 2.
layout(binding = 1) uniform usampler2D fields; // of the four samples of a pixel
layout(binding = 3) uniform sampler2D pressed;
// For the next frame, see ink_surface.glsl. Only a steady shot binds and writes it. It has a unit of its own,
// because Mesa compiles a store for whatever format is bound there, even one that never runs.
layout(r32ui, binding = 5) writeonly uniform uimage2D shown;
// Presence of a patch that is small enough to ask, one more than its thirds, in three bits for each kind.
#define THIRDS(k) (5 + 3 * (k))
#define EDGE (kind > 2 ? kind - 2 : kind)
#else
#define EDGE kind
#endif
// The field a pixel connects, 0 for none. In a record a pixel that two fields share connects neither:
// a chin and the neck behind a strap would touch at its tip and count as one patch.
uint fieldOf(ivec2 p, uint name) {
    uint field = leadOf(name);
#ifdef PAINTED
    uvec4 f = texelFetch(fields, p, 0) & 32767u;
    if (int(leadOf(f.x) == field) + int(leadOf(f.y) == field) + int(leadOf(f.z) == field) + int(leadOf(f.w) == field) < 3)
        return 0u;
#endif
    return field;
}

void main() {
    int i = int(gl_GlobalInvocationID.y * gl_NumWorkGroups.x * gl_WorkGroupSize.x + gl_GlobalInvocationID.x);
    int w = int(size.x), n = w * int(size.y);
    if (step_ == 0) {
        if (i >= int(size.y))
            return;
        uint before = 0u;
        int run = 0;
        for (int x = 0; x < w; ++x) {
            int at = i * w + x;
            uvec2 v = texelFetch(source, ivec2(x, i), 0).rg;
            uint field = leadOf(v.y & 65535u), mark = field * 2u;
#ifdef PAINTED
            mark |= uint(fieldOf(ivec2(x, i), v.y & 65535u) == 0u) << 31;
#endif
            float s = unpackSnorm2x16(v.x).x;
            if (EDGE == 1)
                mark |= uint(s > ink[field].shade.w);
            if (EDGE == 2)
                mark |= uint(s > ink[field].deep.w);
#ifdef PAINTED
            if (kind > 2 && (side[at] & (4u << EDGE)) != 0u)
                mark &= ~1u;
#endif
            if (x == 0 || mark != before) {
                run = at;
                parent[at] = at;
                count[at] = 0;
#ifdef PAINTED
                for (int k = 0; zenith.w > .5 && k < 3; ++k)
                    tally[3 * at + k] = 0;
#endif
            }
            start[at] = run;
            // Bits: 1 light, 2 open, 8 and 16 the patches of each that change sides, 64 and 128 those of the
            // second look. The first pass clears them all, the later ones leave earlier decisions alone.
            side[at] = kind == 0 ? 0u : EDGE == 1 ? (side[at] & ~1u) | (mark & 1u) : (side[at] & ~2u) | ((mark & 1u) << 1);
            before = mark;
        }
        return;
    }
    if (i >= n)
        return;
    int a = start[i];
    ivec2 p = ivec2(i % w, i / w);
    if (step_ == 1) {
        int up = i - w;
        if (up < 0 || (i != a && up != start[up]))
            return;
        uint f = fieldOf(p, texelFetch(source, p, 0).g & 65535u),
             g = fieldOf(p - ivec2(0, 1), texelFetch(source, p - ivec2(0, 1), 0).g & 65535u);
        uint bit = uint(EDGE);
        if (f == g && f != 0u && (side[i] & bit) == (side[up] & bit))
            join(a, start[up]);
    } else if (step_ == 2) {
        if (i == a) {
            int j = i + 1, end = (p.y + 1) * w;
            while (j < end && start[j] == a)
                ++j;
            atomicAdd(count[root(a)], j - i);
#ifdef PAINTED
            uint f = texelFetch(source, p, 0).g & 65535u;
            if (kind == 0 && f != 0u)
                atomicAdd(total[int(trait[f].span.z)], j - i);
            if (zenith.w > .5 && kind > 0 && ((side[i] & uint(EDGE)) != 0u) != (kind > 2)) {
                ivec3 sum = ivec3(0);
                for (int k = i; k < j; ++k) {
                    if (kind > 2 && (side[k] & (4u << EDGE)) != 0u)
                        continue; // it is light that leaves, and has a presence of its own
                    uint v = texelFetch(was, ivec2(k % w, p.y), 0).r;
                    int there = int(v >> (EDGE == 1 ? 1 : 6) & 31u);
                    there = (v & 1u) == 0u ? 0 : kind > 2 ? 30 - there : there;
                    sum += ivec3(v & 1u, there > 4, there > 4 ? there : 0);
                }
                note(root(a), sum);
            }
#endif
        }
    } else if (step_ == 3) {
        int area = count[root(a)];
        if (kind == 0) {
            whole[i] = area;
            return;
        }
        uvec2 v = texelFetch(source, p, 0).rg;
        uint field = v.y & 65535u;
#ifdef PAINTED
        vec2 share = vec2(trait[field].feel.y, mapSpan.w / .016);
        float least = share.x * share.y * share.y * float(total[int(trait[field].span.z)]);
#else
        float edge = mapSpan.w * unpackHalf2x16(v.y >> 16).x, least = edge * edge;
#endif
#ifdef PAINTED
        if (zenith.w > .5) {
            least = least > 0. ? max(20. * size.w * size.w, least) : 0.;
            if (fieldOf(p, field) != 0u && float(area) < 4. * least && ((side[i] & uint(EDGE)) != 0u) != (kind > 2)) {
                // Light that is on its way out counts as shade at once. Measured any later, the shade around it
                // would be found too small as well, and the two would trade places.
                int there = presence(root(a), area, least, 5 * whole[i] < 7 * area, 2);
                side[i] |= uint(there + 1) << THIRDS(kind) | (leaving ? (kind > 2 ? 32u : 4u) << EDGE : 0u);
            }
            return;
        }
#endif
        if (fieldOf(p, field) != 0u && least > 0. && float(area) < max(20. * size.w * size.w, least) && 5 * whole[i] >= 7 * area)
#ifdef PAINTED
            if (((side[i] & uint(EDGE)) != 0u) != (kind > 2)) // light patches, then those of shade
                side[i] |= (kind > 2 ? 32u : 4u) << EDGE;
#else
            side[i] |= 4u << kind; // decided now, applied when nobody reads the old side any more
#endif
    } else {
        uvec2 v = texelFetch(source, p, 0).rg;
        uint field = leadOf(v.y & 65535u), bits = side[i];
        vec2 s = vec2(unpackSnorm2x16(v.x).x);
        s = vec2(toneSign(s.x, ink[field].shade.w), toneSign(s.y, ink[field].deep.w));
#ifdef PAINTED
        if (zenith.w > .5) {
            vec2 light = vec2(greaterThan(s, vec2(0.)));
            for (int k = 1; k < 5; ++k) {
                uint there = bits >> THIRDS(k) & 7u;
                if (there == 0u)
                    continue;
                int e = (k - 1) & 1;
                // Light that leaves is not part of the shade around it. If even together they are too small,
                // light has it: it stays as it was.
                bool gone = (bits & (8u << e)) != 0u;
                if (gone && (k > 2 || (bits & (64u << e)) != 0u))
                    continue;
                float share = float(there - 1u) / 3., other = k > 2 ? .42 : -.42;
                s[e] = mix(other, s[e], share);
                light[e] = k > 2 ? 1. - share * (1. - light[e]) : share * light[e];
            }
            uvec2 levels = uvec2(light * 30. + .5);
            uint strokes = uint(texelFetch(pressed, p, 0).r * 30. + .5);
            // A pixel that two fields share is in no patch. Its tone is as it was before any of them went.
            uint name = fieldOf(p, v.y & 65535u) == 0u ? 0u : uint(trait[v.y & 65535u].edge.w);
            imageStore(shown, p, uvec4(name | levels.x << 15 | levels.y << 20 | strokes << 25));
        } else if ((bits & 72u) != 0u)
            s.x = (bits & 64u) != 0u ? .42 : -.42;
        if (zenith.w < .5 && (bits & 144u) != 0u)
            s.y = (bits & 128u) != 0u ? .42 : -.42;
#else
        if ((bits & 8u) != 0u)
            s.x = (bits & 1u) != 0u ? -.42 : .42;
        if ((bits & 16u) != 0u)
            s.y = (bits & 2u) != 0u ? -.42 : .42;
#endif
        imageStore(dest, p, uvec4(packSnorm2x16(s), v.y, 0u, 0u));
    }
}
