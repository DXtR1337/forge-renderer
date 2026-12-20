// SPDX-License-Identifier: MIT
// Only this file is built for AVX2. The CPU and operating system checks live in bvh.cpp.
#include "bvh.hpp"
#include <immintrin.h>
#include <cstring>
#include <cstddef>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace forge {
using std::max;
using std::partition;
namespace {
// Mask operations always have at least one set bit.
int firstBit(unsigned mask) {
#if defined(_MSC_VER)
    unsigned long n;
    _BitScanForward(&n, mask);
    return int(n);
#else
    return __builtin_ctz(mask);
#endif
}
int lastBit(unsigned mask) {
#if defined(_MSC_VER)
    unsigned long n;
    _BitScanReverse(&n, mask);
    return int(n);
#else
    return 31 - __builtin_clz(mask);
#endif
}
// [low.xyz, -high.xyz, unused, unused] lets a single minimum extend the six limits.
// Reading two centre coordinates in spare lanes stays inside the same Ref.
// In a tie, MINPS keeps its second operand. Use the same first-wins rule as std::min.
struct Lane {
    __m256 v;
    static Lane blank() { return {_mm256_set1_ps(1e24f)}; }
    static __m256 flip() { return _mm256_setr_ps(0.f, 0.f, 0.f, -0.f, -0.f, -0.f, 0.f, 0.f); }
    static Lane load(const Hierarchy::Ref& r) {
        __m256 q;
        static_assert(offsetof(Hierarchy::Ref, bb) == 0 && sizeof(Bounds) == 24, "Bounds layout");
        std::memcpy(&q, &r, sizeof q);
        return {_mm256_xor_ps(q, flip())};
    }
    void add(Lane b) { v = _mm256_min_ps(b.v, v); }
    Bounds box() const {
        auto q = _mm256_xor_ps(v, flip());
        Bounds b;
        std::memcpy(static_cast<void*>(&b), &q, sizeof b);
        return b;
    }
    float area() const {
        // d is the negative extent. Products and left-to-right additions match Bounds::area.
        auto hi = _mm256_extractf128_ps(v, 1), lo = _mm256_castps256_ps128(v);
        auto upper = _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(hi), _mm_castps_si128(lo), 12));
        auto d = _mm_add_ps(lo, upper);
        auto e = _mm_shuffle_ps(d, d, _MM_SHUFFLE(3, 0, 2, 1));
        auto sides = _mm_mul_ps(d, e);
        auto a = _mm_cvtss_f32(sides), b = _mm_cvtss_f32(_mm_shuffle_ps(sides, sides, 0x55));
        return (a + b) + _mm_cvtss_f32(_mm_shuffle_ps(sides, sides, 0xaa));
    }
};
static __m128 midpoint(const Hierarchy::Ref& r) {
    __m128 v;
    static_assert(sizeof r == 40 && offsetof(Hierarchy::Ref, ctr) == 24, "Unexpected ref stride");
    std::memcpy(&v, reinterpret_cast<const unsigned char*>(&r) + 24, sizeof v);
    return _mm_blend_ps(v, _mm_setzero_ps(), 8);
}
} // namespace
void Hierarchy::splitAvx2(int node, int begin, int end, int level) {
    maxDepth = max(maxDepth, level);
    int n = end - begin;
    Lane hull = Lane::blank();
    if (n <= 3 || level >= 43) {
        for (int i = begin; i < end; i++)
            hull.add(Lane::load(refs[i]));
        nodes[node] = {hull.box().lo, begin, hull.box().hi, n};
        return;
    }
    auto lo = _mm_set1_ps(1e24f), hi = _mm_set1_ps(-1e24f);
    for (int i = begin; i < end; i++) {
        const auto& r = refs[i];
        hull.add(Lane::load(r));
        auto ctr = midpoint(r);
        lo = _mm_min_ps(ctr, lo);
        hi = _mm_max_ps(ctr, hi);
    }
    Bounds b = hull.box();
    nodes[node] = {b.lo, begin, b.hi, n};
    constexpr int B = 12;
    Lane bins[3][B];
    int count[3][B]{};
    unsigned mask[3]{};
    for (auto& row : bins)
        for (auto& bin : row)
            bin = Lane::blank();
    auto span = _mm_sub_ps(hi, lo);
    auto active = _mm_cmpgt_ps(span, _mm_set1_ps(1e-8f));
    auto factor =
        _mm_and_ps(active, _mm_div_ps(_mm_set1_ps(B - .002f), _mm_blendv_ps(_mm_set1_ps(1.f), span, active)));
    alignas(16) float origin[4], inv[4];
    _mm_store_ps(origin, lo);
    _mm_store_ps(inv, factor);
    for (int i = begin; i < end; i++) {
        auto& r = refs[i];
        auto index = _mm_cvttps_epi32(_mm_mul_ps(_mm_sub_ps(midpoint(r), lo), factor));
        // Validated finite centres are never smaller than origin.
        index = _mm_min_epu32(index, _mm_set1_epi32(B - 1));
        const int x = _mm_cvtsi128_si32(index), y = _mm_extract_epi32(index, 1),
                  z = _mm_extract_epi32(index, 2);
        Lane box = Lane::load(r);
        bins[0][x].add(box);
        bins[1][y].add(box);
        bins[2][z].add(box);
        mask[0] |= 1u << x;
        mask[1] |= 1u << y;
        mask[2] |= 1u << z;
        ++count[0][x];
        ++count[1][y];
        ++count[2][z];
    }
    float best = 1e30f;
    int axis = -1, cut = -1;
    for (int a = 0; a < 3; a++) {
        if (!inv[a])
            continue;
        Lane p = Lane::blank(), q = Lane::blank();
        int pn = 0, qn = 0;
        float pc[B];
        unsigned activeBins = mask[a];
        // An empty bin repeats the previous suffix score. Keep the highest cut in a tie,
        // exactly as the descending scalar scan does. Each prefix belongs to the next occupied bin.
        for (auto remains = activeBins; remains;) {
            int j = firstBit(remains);
            remains &= remains - 1;
            p.add(bins[a][j]);
            pn += count[a][j];
            if (remains)
                pc[firstBit(remains)] = p.area() * float(pn);
        }
        while (activeBins && (activeBins & (activeBins - 1))) {
            int j = lastBit(activeBins);
            activeBins ^= 1u << j;
            q.add(bins[a][j]);
            qn += count[a][j];
            if (qn && pc[j] + q.area() * float(qn) < best) {
                best = pc[j] + q.area() * float(qn);
                axis = a;
                cut = j;
            }
        }
    }
    if (axis < 0 || ((best > b.area() * (float(n) - 1.f)) && n <= 9))
        return;
    int mid = int(partition(refs.begin() + begin, refs.begin() + end,
                            [&](const Ref& r) { return (r.ctr[axis] - origin[axis]) * inv[axis] < cut; }) -
                  refs.begin());
    if (mid <= begin || mid >= end)
        return;
    int k = int(nodes.size());
    nodes[node].offset = k;
    nodes[node].count = -axis - 1;
    nodes.resize(k + 2);
    splitAvx2(k, begin, mid, level + 1);
    splitAvx2(k + 1, mid, end, level + 1);
}

} // namespace forge
