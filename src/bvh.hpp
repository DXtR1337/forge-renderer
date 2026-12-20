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
// Alternative std430 streams. Scalar GLSL fields avoid vec3 alignment padding.
struct Points {
    V a, b, c;
};
struct Shading {
    Data data;
    u32 na, nb, nc;
};
static_assert(sizeof(Points) == 36 && sizeof(Shading) == 44, "Split stream stride");
struct Hierarchy {
    const bool separate;
    explicit Hierarchy(bool splitStorage = false) : separate(splitStorage) {}
    struct Ref {
        Bounds bb;
        V ctr;
        int idx;
    };
    std::vector<Ref> refs;
    std::vector<Node> nodes;
    std::vector<Tri> triangles;
    std::vector<Data> attrib;
    std::vector<Points> geometry;
    std::vector<Shading> shading;
    std::size_t count() const { return separate ? geometry.size() : triangles.size(); }
    int maxDepth = 0;
    void build(const Mesh&, const std::vector<Material>&, bool packed = true);
    // A changed face count, incompatible encoding or missing correspondence requires a full build.
    bool refit(const Mesh&, const std::vector<Material>&, bool packed = true);
    void releaseScratch();

  private:
    bool encoded = false;
    void pack(const Mesh&, const std::vector<Material>&);
    void split(int node, int begin, int end, int level);
};
} // namespace forge
