// SPDX-License-Identifier: MIT
// Drops the shortest strokes that come from a step in depth. A crease that only just passes the threshold
// leaves dots, and dots blink from one drawing to the next.
layout(rgba16ui, binding = 0) uniform uimage2D fields; // the top bit of each sample marks a step
layout(location = 0) uniform int step_;    // 0 runs, 1 join, 2 count, 3 drop
layout(r8, binding = 7) writeonly uniform image2D pressed; // a unit of its own, see ink_islands.glsl
layout(location = 1) uniform float least;  // pixels at 1080 lines of a stroke that is one pixel wider all around

bool marked(ivec2 p, ivec2 extent) {
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            ivec2 q = p + ivec2(x, y);
            if (all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, extent)) &&
                any(greaterThan(imageLoad(fields, q), uvec4(32767u))))
                return true;
        }
    return false;
}
void main() {
    int i = int(gl_GlobalInvocationID.y * gl_NumWorkGroups.x * gl_WorkGroupSize.x + gl_GlobalInvocationID.x);
    ivec2 extent = ivec2(size.xy);
    int w = extent.x;
    if (step_ == 0) { // a run is a row of marked pixels, everything else starts nowhere
        if (i >= extent.y)
            return;
        int run = -1;
        for (int x = 0; x < w; ++x) {
            int at = i * w + x;
            if (!marked(ivec2(x, i), extent))
                run = -1;
            else if (run < 0) {
                run = at;
                parent[at] = at;
                count[at] = 0;
                for (int k = 0; zenith.w > .5 && k < 3; ++k)
                    tally[3 * at + k] = 0;
            }
            start[at] = run;
        }
        return;
    }
    if (i >= w * extent.y || start[i] < 0)
        return;
    ivec2 p = ivec2(i % w, i / w);
    int a = start[i];
    if (step_ == 1) {
        for (int x = -1; x <= 1; ++x)
            if (p.y > 0 && p.x + x >= 0 && p.x + x < w && start[i - w + x] >= 0 &&
                (i == a || x != 0 || start[i - w] == i - w))
                join(a, start[i - w + x]);
    } else if (step_ == 2) {
        if (i == a) {
            int j = i + 1, end = (p.y + 1) * w;
            while (j < end && start[j] == a)
                ++j;
            atomicAdd(count[root(a)], j - i);
            if (zenith.w > .5) {
                ivec3 sum = ivec3(0);
                for (int k = i; k < j; ++k) {
                    uint v = texelFetch(was, ivec2(k % w, p.y), 0).r;
                    int there = int(v >> 11 & 31u);
                    sum += ivec3(v & 1u, there > 4, there > 4 ? there : 0);
                }
                note(root(a), sum);
            }
        }
    } else if (zenith.w > .5) {
        int there = presence(root(a), count[root(a)], least * size.w, false, 5);
        imageStore(pressed, p, vec4(float(there) / 3.));
        if (there == 0)
            imageStore(fields, p, imageLoad(fields, p) & 32767u);
    } else if (float(count[root(a)]) < least * size.w)
        imageStore(fields, p, imageLoad(fields, p) & 32767u);
}
