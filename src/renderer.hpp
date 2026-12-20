#pragma once
#include "bvh.hpp"
namespace forge {
enum class Denoise { Guided, Off, OidnCpu, OidnCuda };
enum class Path { Reference, Packed, Tiles };
struct Options {
    int width = 960, height = 540, spp = 16, shutter = 1, frames = 1, start = 0, fps = 24, rows = 0,
        batch = 1, tile = 4;
    double exposureTime = .5;
    bool audit = false, detail = true, sequence = false, quickEdges = false;
    bool localStack = false, countRays = false;
    bool ring = false, autoBatch = false, phaseFlush = false, refit = false;
    // A bit identifies a lamp slot in the stage. Unassigned slots belong to the remainder.
    u32 groupA = 0x31u, groupB = ~0x31u;
    std::function<void(int, int, int, const Stage&, const std::vector<float>&)> capture;
    // Only the owning CLI releases CPU copies after upload. Library callers may reuse their World.
    bool consumeAssets = false;
    Builder builder = Builder::Auto;
    Path path = Path::Packed;
    Effect::Kind effect = Effect::None;
    Denoise denoise = Denoise::Guided;
    // Shot-local frame numbers allow sparse previews and exact edits in one GPU session.
    std::vector<int> frameIndices;
    std::filesystem::path shaders;
    std::filesystem::path oidn;
};
struct RayCounts {
    // Primary, continuation, shadow, blocked, fixed walks, moving walks,
    // boxes, triangles, surface calls, candidate lamps, weighted lamps.
    std::array<std::uint64_t, 11> totals{};
    u32 stackPeak = 0;
};
struct Result {
    RayCounts rays;
    int index = 0;
    double cpuMs = 0, rayMs = 0, postMs = 0, elapsedMs = 0;
    double throttleMs = 0;
    int queueChecks = 0, queueWaits = 0;
    double buildMs = 0, uploadMs = 0, fenceMs = 0, readMs = 0;
    int rows = 0, batch = 0, launches = 0, flushes = 0, waits = 0, refits = 0;
    std::uint64_t uploaded = 0, reserved = 0, triangles = 0, nodes = 0;
    std::string renderer, driver;
    std::vector<u8> rgba;
    // Unnormalized RGBA32F sum (RGB radiance and squared luma), only requested for audits and HDR export.
    std::vector<float> accum;
};
using Submit = std::function<void(const Result&)>;
void checkShaders(const std::filesystem::path& dir);
void render(World& world, const Options& options, bool retainHdr, const Submit& submit);
} // namespace forge
