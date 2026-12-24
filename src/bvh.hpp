#pragma once
#include "scene.hpp"

namespace forge {
struct Bounds {
    V lo{1e24f, 1e24f, 1e24f}, hi{-1e24f, -1e24f, -1e24f};
    void add(V a) {
        lo = smaller(lo, a);
        hi = larger(hi, a);
    }
    void add(const Bounds& b) {
        lo = smaller(lo, b.lo);
        hi = larger(hi, b.hi);
    }
    float area() const {
        V d = hi - lo;
        return d.x * d.y + d.y * d.z + d.z * d.x;
    }
};
// Layout matches the std430 shader records. Leaf descriptors have 24 index bits,
// 6 count bits and two tag bits. Large coincident leaves use an escape record.
struct Node {
    V lo;
    int offset;
    V hi;
    int count;
};
struct Tri {
    V a;
    u32 na;
    V b;
    u32 nb;
    V c;
    u32 nc;
};
struct Data {
    float au, av, bu, bv, cu, cv;
    u32 mat;
    float ratio;
};
static_assert(sizeof(Node) == 32 && sizeof(Tri) == 48 && sizeof(Data) == 32, "Incompatible std430 layout");
enum class Builder { Auto, Scalar, Avx2 };
Builder chooseBuilder(Builder requested);

struct Hierarchy {
    struct Ref {
        Bounds bb;
        V ctr;
        int idx;
    };
    std::vector<Ref> refs;
    std::vector<Node> nodes;
    std::vector<Tri> triangles;
    std::vector<Data> attrib;
    int maxDepth = 0;
    void build(const Mesh&, const std::vector<Material>&, bool packed = true, Builder builder = Builder::Auto);
    // A changed face count, incompatible encoding or missing correspondence requires a full build.
    bool refit(const Mesh&, const std::vector<Material>&, bool packed = true);
    // Opaque map-only rasterisation has no moving-tree traversal. One bounds record
    // still drives the shadow atlas. This layout must not reach a ray shader.
    void rasterOnly(const Mesh&, const std::vector<Material>&);
    void releaseScratch();

  private:
    bool encoded = false;
    void pack(const Mesh&, const std::vector<Material>&);
    void splitAvx2(int node, int begin, int end, int level);
    void split(int node, int begin, int end, int level);
};
} // namespace forge
