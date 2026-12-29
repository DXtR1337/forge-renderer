// SPDX-License-Identifier: MIT
// Finds connected pixels. Each row is cut into runs, touching runs are joined in a lock-free forest, and
// the root of a run counts the pixels of its whole patch.
layout(local_size_x = 64) in;
layout(std430, binding = 0) buffer Start { int start[]; };
layout(std430, binding = 1) coherent buffer Parent { int parent[]; };
layout(std430, binding = 2) buffer Count { int count[]; };
layout(std430, binding = 5) buffer State { int failed; int total[512]; }; // total: pixels of each figure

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
