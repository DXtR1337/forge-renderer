// SPDX-License-Identifier: MIT
// Finds connected pixels. Each row is cut into runs, touching runs are joined in a lock-free forest, and
// the root of a run counts the pixels of its whole patch.
layout(local_size_x = 64) in;
layout(std430, binding = 0) buffer Start { int start[]; };
layout(std430, binding = 1) coherent buffer Parent { int parent[]; };
layout(std430, binding = 2) buffer Count { int count[]; };
layout(std430, binding = 5) buffer State { int failed; int total[512]; }; // total: pixels of each figure

#ifdef PAINTED
layout(std430, binding = 8) buffer Tally { int tally[]; }; // of each patch: pixels known from the frame before,
                                                          // those that showed it, and how much, up to 30 each
layout(binding = 2) uniform usampler2D was; // 1 known, then presence of light, deep light and strokes, 5 bits each
// How present a patch or a stroke is in this frame, in thirds. One that is there leaves later than it would come,
// and both take three drawings. `same`: the share of it, in tenths, that has to be there from before.
bool leaving; // whether it is on its way out, or gone
int presence(int patch_, int area, float least, bool stays, int same) {
    int known = tally[3 * patch_], there = tally[3 * patch_ + 1];
    leaving = float(area) < least && !stays;
    if (zenith.w < 1.5 || 10 * known < 3 * area)
        return leaving ? 0 : 3;
    int before = 10 * there < same * known ? 0 : clamp((tally[3 * patch_ + 2] + 5 * there) / (10 * there), 1, 3);
    if (float(area) >= 4. * least)
        return 3;
    leaving = float(area) < least * (before > 0 ? .6 : 1.4) && !stays;
    return zenith.w < 2.5 ? before : clamp(before + (leaving ? -1 : 1), 0, 3);
}
void note(int patch_, ivec3 seen_) {
    for (int k = 0; k < 3; ++k)
        if (seen_[k] != 0)
            atomicAdd(tally[3 * patch_ + k], seen_[k]);
}
#endif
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
