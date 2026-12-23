// SPDX-License-Identifier: MIT
#pragma once
#include "gl.hpp"
#include "renderer.hpp"

namespace forge::gl {
// The visibility buffer and light volume live in one render context.
// All scene data already resides in the same SSBOs as the path tracer.
class Hybrid : Unique {
    struct Pass {
        Program program;
        int first = -1, count = -1, live = -1, row = -1, sensor = -1;
        int low = -1, span = -1, sphere = -1, uniformLighting = -1, freshLobes = -1, filmLight = -1,
            filmAir = -1;
        void compile(const std::filesystem::path&, const std::string&, const std::string&);
    };
    GLuint vao = 0, fbo = 0, shadowFbo = 0;
    int fixedCount = 0, side = 0, allocated = 0;
    V low{}, span{};
    Bounds bounds;
    Row sun{};
    std::vector<GLuint> timestamps;
    Buffer environment, tickets;
    int ticketBinding = 7;
    Texture visibility, depth, irradiance, normals, properties, filmSample, atlas, response, primary;
    Stage key{}, mapKey{}, centralLight{}, lastLamps{};
    // Only the moving casters' projected rectangle needs restoration.
    struct Patch {
        int x = 0, y = 0, w = 0, h = 0;
    };
    std::array<Patch, 32 * 6> restore{};
    // Contiguous triangle ranges of BVH subtrees. A depth-only map is
    // order independent, so drawing just the clusters inside a face's
    // clip volume gives exactly the same texels as drawing all of them.
    struct Cluster {
        V lo;
        int first;
        V hi;
        int count;
    };
    std::vector<Cluster> fixedClusters, liveClusters;
    std::vector<GLint> drawFirst;
    std::vector<GLsizei> drawCount;
    static void gather(const Hierarchy&, int target, std::vector<Cluster>&);
    Patch project(V lo, V hi, Row lamp, int face) const;
    Patch cull(const std::vector<Cluster>&, int base, Row lamp, int face);
    void submit();
    bool lampMoved(const Stage&, int lamp, bool exact) const;
    bool similarLighting(const Stage&, const Stage&) const;
    Texture scenery;
    std::vector<Tri> centrePose;
    bool mapsValid = false, changeWithinExposure = false, lightingDrift = false, cutouts = false;
    bool movingShadow(const Hierarchy&) const;
    Patch coverage(const Hierarchy&, Row, int) const;
    bool prepared = false, strict = false;
    Program screen, bake, shadow, lens, velocity, tiler, smear, unpark, reach, dilate, sorter, shrink, stack,
        airLens;
    float pupil = 1.f;
    Pass surface, direct, diffuse, reflection, resolve, select, smoothX, smoothY, occlusion, air;
    FilmLook look{};
    Texture occlusionMap, airMap, airRaw, motionMap, motionNear, motionTiles;
    // Depth of field layers: premultiplied colour and phase count, near and far,
    // their circles, the reach of the near one, and its final coverage.
    Texture nearSum, farSum, topSum, spread, reachTiles[2], cover;
    int tile = 8, samples = 1;
    Stage earlier{};
    GLuint earlierMesh = 0;
    bool sameOrder = false, moved = false;
    int lastMoving = 0;
    void maps(const Stage&, const Hierarchy&, Result&, bool casters, bool exact);
    void mark(int index) const;
    double duration(int index) const;

  public:
    static constexpr int cols = 12, rows = 12, layers = 8, directions = 128;
    static constexpr int paths = cols * rows * layers * directions;
    void compile(const Options&, const std::string& definitions);
    void initialize(const Options&, const Mesh& fixed, const Hierarchy* tree = nullptr);
    void bindVolume() const;
    // Returns true if the lighting changed. Called after publishing the pose.
    bool prepare(const Stage&, GLuint stage);
    void draw(const Options&, const Stage&, const Hierarchy&, int sample, int phase, int strip, bool opens,
              const Texture& info, Result&);
    void develop(Texture& accum, Texture& guide, Texture& info, Texture& spare, bool pinhole);
    bool layered() const { return stack.id != 0; }
    // The mesh of the phase before this one, still resident in the upload ring.
    void follow(GLuint mesh, bool order) {
        earlierMesh = mesh;
        sameOrder = order;
    }
    // Join the shutter phases into continuous streaks. Once per frame.
    void join(Texture& accum, Texture& guide);
    // Light in the air, once per frame after the last phase.
    void march(const Options&, int frame);
    void collect(Result&) const;
    ~Hybrid();
};
} // namespace forge::gl
