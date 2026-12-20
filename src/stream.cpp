#include "scene.hpp"
#include <cstring>
#include <ostream>

namespace forge {
namespace {
constexpr u32 streamMagic = 0x46534c41;
constexpr std::size_t maxVertices = 20000000, maxFaces = 16000000, maxTextureBytes = 1024ull << 20;
void require(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}
bool valid(float x) {
    return std::isfinite(x) && std::abs(x) <= 1e7f;
}
bool valid(V v) {
    return valid(v.x) && valid(v.y) && valid(v.z);
}
void bytes(std::istream& s, void* p, std::size_t n) {
    if (n && !s.read(static_cast<char*>(p), static_cast<std::streamsize>(n)))
        throw std::runtime_error("Truncated Forge scene stream");
}
std::size_t count(std::istream& s, std::size_t max) {
    u32 value;
    bytes(s, &value, 4);
    require(value <= max, "Scene count exceeds limit");
    return value;
}
template <class T> void records(std::istream& s, std::vector<T>& v, std::size_t n) {
    // Incremental reads prevent a forged length in an empty input from triggering
    // an immediate multi-gigabyte allocation.
    v.clear();
    while (v.size() < n) {
        auto start = v.size();
        auto chunk = std::min(n - start, std::size_t(1048576) / sizeof(T));
        v.resize(start + chunk);
        bytes(s, v.data() + start, chunk * sizeof(T));
    }
}
void readMesh(std::istream& s, Mesh& m) {
    auto nv = count(s, maxVertices), nf = count(s, maxFaces);
    require(!nf || nv >= 3, "Faces require vertices");
    records(s, m.vertices, nv);
    records(s, m.faces, nf);
}
template <class T> void write(std::ostream& out, const T* p, std::size_t n = 1) {
    if (n && !out.write(reinterpret_cast<const char*>(p), static_cast<std::streamsize>(n * sizeof(T))))
        throw std::runtime_error("Scene write failed");
}
void number(std::ostream& out, std::size_t n) {
    auto v = static_cast<u32>(n);
    write(out, &v);
}
void writeMesh(std::ostream& out, const Mesh& m) {
    number(out, m.vertices.size());
    number(out, m.faces.size());
    write(out, m.vertices.data(), m.vertices.size());
    write(out, m.faces.data(), m.faces.size());
}
} // namespace
void validateMesh(const Mesh& mesh, std::size_t materialCount) {
    require(materialCount >= 1 && materialCount <= 8192, "Expected 1 to 8192 materials");
    require(mesh.vertices.size() <= maxVertices && mesh.faces.size() <= maxFaces, "Mesh too large");
    for (auto& v : mesh.vertices)
        require(valid(v.p) && valid(v.n) && valid(v.u) && valid(v.v), "Invalid vertex");
    for (auto& f : mesh.faces) {
        require(std::max({f.a, f.b, f.c}) < mesh.vertices.size(), "Face refers to missing vertex");
        require((f.m & 8191u) < materialCount, "Face refers to missing material");
    }
}
void validateAssets(const World& world) {
    require(!world.materials.empty() && world.materials.size() <= 8192, "Expected 1 to 8192 materials");
    std::size_t total = 0;
    for (std::size_t k = 0; k < 6; ++k) {
        require(world.textures[k].size() <= 1024, "Too many texture layers");
        for (auto& t : world.textures[k]) {
            require(t.size() == (std::size_t(128 * 128 * 4) << (2 * k)), "Invalid texture size");
            total += t.size();
            require(total <= maxTextureBytes, "Texture budget exceeded");
        }
    }
    for (auto& m : world.materials) {
        require(valid(m.base.xyz) && valid(m.base.w) && valid(m.glow.xyz) && valid(m.glow.w) &&
                    valid(m.kind) && valid(m.cutoff) && valid(m.normalScale) && valid(m.lightScale),
                "Invalid material");
        for (float map : m.maps) {
            require(valid(map) && std::floor(map) == map && map >= -1 && map < 6 * 4096, "Invalid map key");
            if (map >= 0)
                require((u32(map) & 4095u) < world.textures[u32(map) >> 12u].size(),
                        "Texture layer out of range");
        }
    }
}
void validateStage(const Stage& s) {
    auto& rows = s.rows;
    for (auto r : rows)
        require(valid(r.xyz) && valid(r.w), "Invalid frame record");
    float n = rows[8].xyz.z;
    require(n >= 0 && n <= 32 && n == std::floor(n), "Invalid light count");
    require(rows[0].w > 0 && rows[1].w > 0 && rows[2].w >= 0 && rows[4].w >= 0, "Invalid camera");
    for (int k = 1; k <= 3; k++) {
        require(std::abs(square(rows[k].xyz) - 1) < .01f, "Camera axis is not normalized");
        for (int m = 1; m < k; m++)
            require(std::abs(dot(rows[k].xyz, rows[m].xyz)) < .01f, "Camera axes are not orthogonal");
    }
}
World readStream(std::istream& in) {
    u32 magic;
    bytes(in, &magic, 4);
    require(magic == streamMagic, "Not a Forge scene (magic 0x46534c41)");
    World world;
    std::size_t budget = maxTextureBytes;
    for (int k = 0; k < 6; k++) {
        std::size_t layer = std::size_t(128 * 128 * 4) << (2 * k);
        auto n = count(in, std::min<std::size_t>(1024, budget / layer));
        budget -= n * layer;
        world.textures[k].resize(n);
        for (auto& t : world.textures[k])
            records(in, t, layer);
    }
    records(in, world.materials, count(in, 8192));
    validateAssets(world);
    readMesh(in, world.fixed);
    world.animate = [&in](Pose& pose, double) {
        bytes(in, &pose.stage, sizeof(Stage));
        validateStage(pose.stage);
        readMesh(in, pose.moving);
    };
    return world;
}
void writeWorld(std::ostream& out, const World& world) {
    validateAssets(world);
    validateMesh(world.fixed, world.materials.size());
    write(out, &streamMagic);
    for (auto& layers : world.textures) {
        number(out, layers.size());
        for (auto& t : layers)
            write(out, t.data(), t.size());
    }
    number(out, world.materials.size());
    write(out, world.materials.data(), world.materials.size());
    writeMesh(out, world.fixed);
}
void writePose(std::ostream& out, const Pose& p) {
    validateStage(p.stage);
    write(out, &p.stage);
    writeMesh(out, p.moving);
}
int shutterSamples(int phase, int count, int spp) {
    // Phases visit centre, -1, +1, -2, +2, ... . Give any remainder
    // to symmetric pairs, with one extra at the centre for an odd remainder.
    const int extra = spp % count, regular = spp / count;
    if (phase == 0)
        return regular + extra % 2;
    if (extra < 2)
        return regular;
    // The variance of the uniform shutter in phase steps is (count²-1)/12.
    // Among at most 16 subsets, pick the pairs closest to this second moment.
    int bestMask = 0, least = 100000;
    for (int mask = 1; mask < (1 << (count / 2)); ++mask) {
        int pairs = 0, sum = 0;
        for (int j = 1; j <= count / 2; ++j)
            if (mask & (1 << (j - 1))) {
                ++pairs;
                sum += j * j;
            }
        int error = std::abs(24 * sum - extra * (count * count - 1));
        if (pairs == extra / 2 && error < least) {
            least = error;
            bestMask = mask;
        }
    }
    return regular + ((bestMask >> ((phase - 1) / 2)) & 1);
}
double shutterTime(int phase, int count, double frame, double fraction) {
    // Phase zero is the exposure centre. Keep the remaining samples in symmetric pairs.
    if (!phase)
        return frame;
    int side = phase % 2 ? -1 : 1;
    return frame + fraction * side * ((phase + 1) / 2) / double(count);
}
} // namespace forge
