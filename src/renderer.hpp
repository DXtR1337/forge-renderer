#pragma once
#include "scene.hpp"
namespace forge {
enum class Denoise { Guided, Off, OidnCpu, OidnCuda };
enum class Path { Reference, Packed, Tiles };
struct Options {
    int width = 960, height = 540, spp = 16, shutter = 1, frames = 1, start = 0, fps = 24, rows = 0,
        batch = 1, tile = 4;
    double exposureTime = .5;
    bool audit = false, detail = true, sequence = false, quickEdges = false;
    bool localStack = false;
    Path path = Path::Packed;
    Effect::Kind effect = Effect::None;
    Denoise denoise = Denoise::Guided;
    std::filesystem::path shaders;
    std::filesystem::path oidn;
};
struct Result {
    int index = 0;
    double cpuMs = 0, rayMs = 0, postMs = 0, elapsedMs = 0;
    std::vector<u8> rgba;
    // Unnormalized RGBA32F sum (RGB radiance and squared luma), only requested for audits and HDR export.
    std::vector<float> accum;
};
using Submit = std::function<void(const Result&)>;
void checkShaders(const std::filesystem::path& dir);
void render(World& world, const Options& options, bool retainHdr, const Submit& submit);
} // namespace forge
