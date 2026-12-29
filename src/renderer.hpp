#pragma once
#include "bvh.hpp"
namespace forge {
enum class Denoise { Guided, Off, OidnCpu, OidnCuda, OidnShared };
enum class Path { Reference, Packed, Tiles, Hybrid, Probe, Mapped, Gloss, Film, Ink };
inline bool isRaster(Path p) {
    return p == Path::Hybrid || p == Path::Mapped || p == Path::Gloss || p == Path::Film;
}
inline bool shadowMaps(Path p) {
    return p == Path::Mapped || p == Path::Gloss || p == Path::Film;
}
// The film look. A negative value takes the default of the path: on for
// --path film, off elsewhere and with --look classic. Zero turns a stage off.
struct FilmLook {
    float ao = -1, contact = -1, air = -1, haze = -1, skin = -1, cream = -1, cat = -1, core = -1, flare = -1,
          halation = -1, grain = -1, print = -1, mist = -1, vignette = -1, aberration = -1, anisotropy = -1,
          reach = -1, smear = -1;
};
// Controls of --path ink. Everything is relative to the default, except hold, a count of frames.
struct InkLook {
    float line = 1, boil = 1, tone = 1, patch = 1, gap = 1, rim = 1, shadow = 1, mist = 1, bloom = 1, grain = 1,
          vignette = 1, hold = 2;
};
struct Options {
    int width = 960, height = 540, spp = 16, shutter = 1, frames = 1, start = 0, fps = 24, rows = 0,
        batch = 1, tile = 4;
    double exposureTime = .5;
    bool audit = false, detail = true, sequence = false, quickEdges = false;
    bool localStack = false, countRays = false;
    bool ring = false, autoBatch = false, phaseFlush = false, refit = false;
    int motionWindow = 0;
    bool poseAhead = false;
    // Exact light comparison for reuse of maps and responses inside an exposure.
    bool strictReuse = false;
    FilmLook look;
    InkLook ink;
    // The world answers for any time, so a held drawing can be asked for again.
    bool replay = false;
    bool classic = false; // the image chain of the path tracer, on the film path
    // 8-bit NV12 and 10-bit P010 are delivery formats. The sink may swap a same-sized buffer.
    bool nv12 = false, p010 = false, profileSteps = false;
    size_t videoBytes() const { return size_t(width) * height * 3 / (p010 ? 1 : 2); }
    std::function<void(std::vector<u8>&)> videoSink;
    // Optional decoration of a verified display buffer, just before delivery.
    // Runs on the producer thread, never on a worker or on HDR data.
    std::function<void(std::vector<u8>&)> finishPixels;
    // A single-pose timeline may update the authored camera and lights
    // for the next shutter tap without replacing the mesh.
    std::function<void(Pose&, double)> restage;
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
    bool instrumented = false, usedField = false;
    int index = 0;
    double cpuMs = 0, rayMs = 0, postMs = 0, elapsedMs = 0;
    double bakeMs = 0, lensMs = 0, throttleMs = 0;
    double downloadMs = -1, filterMs = 0, gradeMs = 0, convertMs = 0;
    double airMs = 0;
    double rasterMs = 0, surfaceMs = 0, mapMs = 0, directMs = 0, diffuseMs = 0, reflectionMs = 0,
           resolveMs = 0;
    int mapFaces = 0;
    int bakes = 0, rasterPasses = 0, probePaths = 0;
    int queueChecks = 0, queueWaits = 0;
    bool reusing = false, rejected = false, rasterOnly = false;
    double ratio = 1., prepWaitMs = 0., pipeWaitMs = 0.;
    std::uint64_t deliveryBytes = 0;
    double buildMs = 0, uploadMs = 0, fenceMs = 0, readMs = 0;
    int rows = 0, batch = 0, launches = 0, flushes = 0, waits = 0, refits = 0;
    std::uint64_t uploaded = 0, reserved = 0, triangles = 0, nodes = 0;
    std::string renderer, driver;
    std::vector<u8> rgba;
    // Unnormalized RGBA32F sum (RGB radiance and squared luma), only requested for audits and HDR export.
    std::vector<float> accum;
};
using Submit = std::function<void(const Result&)>;
// Resolve the defaults of the film look for these options.
FilmLook filmLook(const Options&);
// Parse KEY=VALUE[,KEY=VALUE...] into the look. Throws on an unknown key.
void parseLook(const std::string&, FilmLook&);
void parseInk(const std::string&, InkLook&);
void checkShaders(const std::filesystem::path& dir);
void render(World& world, const Options& options, bool retainHdr, const Submit& submit);
} // namespace forge
