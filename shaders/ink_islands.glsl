// SPDX-License-Identifier: MIT
// Removes specks of light inside shade and of shade inside light, as an animator would. Connected pixels
// of one field on one side of the tone form a patch. Each row is cut into runs, touching runs are joined
// in a lock-free forest, and a patch below the smallest size takes the other side. A patch that is most
// of what is visible of its field stays: a hand behind a curtain may be all shade.
layout(local_size_x = 64) in;
layout(binding = 0) uniform usampler2D source;
layout(rg32ui, binding = 0) writeonly uniform uimage2D dest;
layout(std430, binding = 0) buffer Start { int start[]; };
layout(std430, binding = 1) coherent buffer Parent { int parent[]; };
layout(std430, binding = 2) buffer Count { int count[]; };
layout(std430, binding = 3) buffer Whole { int whole[]; };
layout(std430, binding = 4) buffer Side { uint side[]; };
layout(std430, binding = 5) buffer State { int failed; };
layout(std430, binding = 6) readonly buffer Inks { Ink ink[]; };
layout(location = 0) uniform int step_; // 0 runs, 1 join, 2 count, 3 apply, 4 write
layout(location = 1) uniform int kind;  // 0 the whole field, 1 light, 2 deep shade

int root(int i) {
    for (int t = 0; t < 4096; ++t) {
        int j = atomicAdd(parent[i], 0);
        if (j == i)
            return i;
        i = j;
    }
    atomicOr(failed, 1);
    return i;
}
void join(int a, int b) {
    for (int t = 0; t < 256; ++t) {
        a = root(a);
        b = root(b);
        if (a == b)
            return;
        int high = max(a, b);
        if (atomicCompSwap(parent[high], high, min(a, b)) == high)
            return;
    }
    atomicOr(failed, 2);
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
            float s = unpackSnorm2x16(v.x).x;
            if (kind == 1)
                mark |= uint(s > ink[field].shade.w);
            if (kind == 2)
                mark |= uint(s > ink[field].deep.w);
            if (x == 0 || mark != before) {
                run = at;
                parent[at] = at;
                count[at] = 0;
            }
            start[at] = run;
            // Bits: 1 light, 2 open, 8 and 16 the patches of each that change sides. The first pass clears
            // them all, the later ones leave the decisions of the pass before alone.
            side[at] = kind == 0 ? 0u : kind == 1 ? (side[at] & ~1u) | (mark & 1u) : (side[at] & ~2u) | ((mark & 1u) << 1);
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
        uint f = leadOf(texelFetch(source, p, 0).g & 65535u), g = leadOf(texelFetch(source, p - ivec2(0, 1), 0).g & 65535u);
        uint bit = kind == 0 ? 0u : uint(kind);
        if (f == g && f != 0u && (side[i] & bit) == (side[up] & bit))
            join(a, start[up]);
    } else if (step_ == 2) {
        if (i == a) {
            int j = i + 1, end = (p.y + 1) * w;
            while (j < end && start[j] == a)
                ++j;
            atomicAdd(count[root(a)], j - i);
        }
    } else if (step_ == 3) {
        int area = count[root(a)];
        if (kind == 0) {
            whole[i] = area;
            return;
        }
        uvec2 v = texelFetch(source, p, 0).rg;
        float scale = unpackHalf2x16(v.y >> 16).x, edge = mapSpan.w * scale;
#ifdef PAINTED
        edge *= trait[v.y & 65535u].feel.y;
#endif
        if ((v.y & 65535u) != 0u && edge > 0. && float(area) < max(20. * size.w * size.w, edge * edge) && 5 * whole[i] >= 7 * area)
            side[i] |= 4u << kind; // decided now, applied when nobody reads the old side any more
    } else {
        uvec2 v = texelFetch(source, p, 0).rg;
        uint field = leadOf(v.y & 65535u), bits = side[i];
        vec2 s = vec2(unpackSnorm2x16(v.x).x);
        s = vec2(toneSign(s.x, ink[field].shade.w), toneSign(s.y, ink[field].deep.w));
        if ((bits & 8u) != 0u)
            s.x = (bits & 1u) != 0u ? -.42 : .42;
        if ((bits & 16u) != 0u)
            s.y = (bits & 2u) != 0u ? -.42 : .42;
        imageStore(dest, p, uvec4(packSnorm2x16(s), v.y, 0u, 0u));
    }
}
