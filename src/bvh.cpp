#include "bvh.hpp"
#if defined(FORGE_HAVE_AVX2) && defined(_MSC_VER)
#include <intrin.h>
#endif
namespace forge {
using std::max;
using std::min;
using std::partition;
namespace {
u32 packn(V v) {
    auto k = [](float x) { return u32(min(1023.f, max(0.f, x * 511.f + 511.5f))); };
    return k(v.x) | (k(v.y) << 10) | (k(v.z) << 20);
}

bool supportsAvx2() {
#if !defined(FORGE_HAVE_AVX2)
    return false;
#elif defined(_MSC_VER)
    int data[4]{};
    __cpuid(data, 0);
    if (data[0] < 7)
        return false;
    __cpuidex(data, 1, 0);
    // FMA, OSXSAVE, AVX and both XMM and YMM state. /arch:AVX2 may use BMI as well.
    constexpr int need = (1 << 12) | (1 << 27) | (1 << 28);
    if ((data[2] & need) != need || (_xgetbv(0) & 6) != 6)
        return false;
    __cpuidex(data, 7, 0);
    constexpr int more = (1 << 3) | (1 << 5) | (1 << 8);
    return (data[1] & more) == more;
#else
    return __builtin_cpu_supports("avx2") != 0;
#endif
}
} // namespace
Builder chooseBuilder(Builder requested) {
    static const bool available = supportsAvx2();
    if (requested == Builder::Avx2 && !available)
        throw std::runtime_error("This build or CPU does not support --builder avx2");
    return available && requested != Builder::Scalar ? Builder::Avx2 : Builder::Scalar;
}
void Hierarchy::split(int node, int begin, int end, int level) {
    maxDepth = max(maxDepth, level);
    Bounds b, cent;
    for (int i = begin; i < end; i++) {
        auto& r = refs[i];
        b.add(r.bb);
        cent.add(r.ctr);
    }
    int n = end - begin;
    nodes[node] = {b.lo, begin, b.hi, n};
    if (n <= 3 || level >= 43)
        return;
    constexpr int B = 12;
    struct Bin {
        Bounds hull;
        int n = 0;
    };
    Bin bins[3][B];
    V inv = cent.hi - cent.lo;
    for (int i = 0; i < 3; i++)
        inv[i] = inv[i] > 1e-8f ? (B - .002f) / inv[i] : 0.f;
    for (int i = begin; i < end; i++) {
        auto& r = refs[i];
        auto c = r.ctr - cent.lo;
        for (int a = 0; a < 3; a++) {
            Bin& k = bins[a][std::clamp(int(c[a] * inv[a]), 0, B - 1)];
            k.hull.add(r.bb);
            k.n++;
        }
    }
    float best = 1e30f;
    int axis = -1, cut = -1;
    for (int a = 0; a < 3; a++) {
        if (!inv[a])
            continue;
        Bounds p, q;
        int pn = 0, qn = 0;
        float pc[B];
        for (int j = 0; j < B - 1; j++) {
            auto& l = bins[a][j];
            p.add(l.hull);
            pn += l.n;
            pc[j] = pn ? p.area() * float(pn) : 1e30f;
        }
        for (int j = B - 1; j > 0; j--) {
            auto& r = bins[a][j];
            q.add(r.hull);
            qn += r.n;
            if (qn && pc[j - 1] + q.area() * float(qn) < best) {
                best = pc[j - 1] + q.area() * float(qn);
                axis = a;
                cut = j;
            }
        }
    }
    if (axis < 0 || ((best > b.area() * (float(n) - 1.f)) && n <= 9))
        return;
    int mid = int(partition(refs.begin() + begin, refs.begin() + end,
                            [&](const Ref& r) { return (r.ctr[axis] - cent.lo[axis]) * inv[axis] < cut; }) -
                  refs.begin());
    if (mid <= begin || mid >= end)
        return;
    int k = int(nodes.size());
    nodes[node].offset = k;
    nodes[node].count = -axis - 1;
    nodes.resize(k + 2);
    split(k, begin, mid, level + 1);
    split(k + 1, mid, end, level + 1);
}

void Hierarchy::releaseScratch() {
    std::vector<Ref>().swap(refs);
}
void Hierarchy::build(const Mesh& mesh, const std::vector<Material>& materials, bool packed,
                      Builder requested) {
    [[maybe_unused]] Builder builder = chooseBuilder(requested);
    validateMesh(mesh, materials.size());
    const auto& vertices = mesh.vertices;
    const auto& faces = mesh.faces;
    const int nf = int(faces.size());
    encoded = packed;
    refs.resize(nf);
    nodes.clear();
    nodes.reserve(nf);
    for (int i = 0; i < nf; i++) {
        auto& f = faces[i];
        V a = vertices[f.a].p, b = vertices[f.b].p, c = vertices[f.c].p;
        Bounds box;
        box.add(a);
        box.add(b);
        box.add(c);
        refs[i] = {box, (box.lo + box.hi) * .5f, i};
    }
    nodes.resize(1);
    maxDepth = 0;
    if (nf) {
#if defined(FORGE_HAVE_AVX2)
        if (builder == Builder::Avx2)
            splitAvx2(0, 0, nf, 0);
        else
#endif
            split(0, 0, nf, 0);
    } else
        nodes[0] = {{1e8f, 1e8f, 1e8f}, 0, {1e8f, 1e8f, 1e8f}, 0};
    pack(mesh, materials);
    if (packed) {
        // Pre-encode the original child descriptors. Never rearrange faces.
        // Preserve the rare escape for a leaf that needs >6 length bits.
        if (nf > 0xffffff)
            throw std::runtime_error("Leaf address overflow");
        const size_t count = nodes.size();
        for (size_t k = 0; k < count; k++) {
            const Node leaf = nodes[k];
            if (leaf.count < 0)
                continue;
            if (leaf.count < 64) {
                nodes[k].offset = int(0x80000000u | (u32(leaf.count) << 24u) | u32(leaf.offset));
            } else {
                auto escape = nodes.size();
                if (escape >= 0x40000000u)
                    throw std::runtime_error("Leaf escape overflow");
                nodes.push_back(leaf);
                nodes[k].offset = int(0xc0000000u | u32(escape));
            }
        }
    }
}
void Hierarchy::pack(const Mesh& mesh, const std::vector<Material>& materials) {
    const auto& vertices = mesh.vertices;
    const auto& faces = mesh.faces;
    const int nf = int(faces.size());
    // Keep masked and tinted shadow flags in the spare two bits of the first normal.
    std::array<u32, 8192> visibility{};
    for (size_t i = 0; i < materials.size(); ++i) {
        auto& m = materials[i];
        if ((m.maps[0] >= 0 && m.cutoff > .001f) || m.kind == 9)
            visibility[i] |= 0x80000000u;
        if (m.kind == 3 || m.kind == 7)
            visibility[i] |= 0x40000000u;
    }

    triangles.resize(nf);
    attrib.resize(nf);
    for (int i = 0; i < nf; i++) {
        auto& f = faces[refs[i].idx];
        auto& a = vertices[f.a];
        auto& b = vertices[f.b];
        auto& c = vertices[f.c];
        V e = b.p - a.p, d = c.p - a.p;
        triangles[i] = {a.p, packn(a.n) | visibility[f.m & 8191u], b.p, packn(b.n), c.p, packn(c.n)};
        float du = b.u - a.u, dv = b.v - a.v, su = c.u - a.u, sv = c.v - a.v;
        float ratio = sqrtf((du * du + dv * dv + su * su + sv * sv) / max(1e-12f, square(e) + square(d)));
        attrib[i] = {a.u, a.v, b.u, b.v, c.u, c.v, f.m, ratio};
    }
}

void Hierarchy::rasterOnly(const Mesh& mesh, const std::vector<Material>& materials) {
    validateMesh(mesh, materials.size());
    // Keep file order. Do not touch padding vertices without a face.
    if (encoded || nodes.size() != 1 || refs.size() != mesh.faces.size()) {
        refs.resize(mesh.faces.size());
        for (size_t j = 0; j < refs.size(); ++j)
            refs[j].idx = int(j);
    }
    encoded = false;
    maxDepth = 0;
    pack(mesh, materials);
    Bounds b;
    for (const auto& t : triangles) {
        b.add(t.a);
        b.add(t.b);
        b.add(t.c);
    }
    if (triangles.empty())
        b.lo = b.hi = V{1.e8f, 1.e8f, 1.e8f};
    nodes.assign(1, Node{b.lo, 0, b.hi, 0});
}

bool Hierarchy::refit(const Mesh& mesh, const std::vector<Material>& materials, bool packed) {
    if (mesh.faces.empty() || mesh.faces.size() != refs.size() || encoded != packed || nodes.empty())
        return false;
    validateMesh(mesh, materials.size());
    // Each original face index occurs once. Even changed connectivity remains conservative.
    pack(mesh, materials);
    // Children and escaped leaves are allocated after their parent. Visit each exactly once.
    for (auto iter = nodes.rbegin(); iter != nodes.rend(); ++iter) {
        auto& node = *iter;
        Bounds box;
        u32 address = u32(node.offset);
        if (node.count < 0) {
            for (auto k : {address, address + 1}) {
                box.add(nodes[k].lo);
                box.add(nodes[k].hi);
            }
        } else if (encoded && (address >> 30) == 3) {
            auto& leaf = nodes[address & 0x3fffffffu];
            box.add(leaf.lo);
            box.add(leaf.hi);
        } else {
            // Escapes store the original positive offset, as do the reference leaves.
            u32 begin = node.offset < 0 ? address & 0xffffffu : address;
            for (u32 j = begin; j < begin + u32(node.count); ++j) {
                const auto& t = triangles[j];
                auto& r = refs[j];
                r.bb = {smaller(smaller(t.a, t.b), t.c), larger(larger(t.a, t.b), t.c)};
                r.ctr = (r.bb.lo + r.bb.hi) * .5f;
                box.add(r.bb);
            }
        }
        node.lo = box.lo;
        node.hi = box.hi;
    }
    return true;
}
} // namespace forge
