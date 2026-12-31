#include "renderer.hpp"
#include "bvh.hpp"
#include "denoise.hpp"
#include "gl.hpp"
#include "hybrid.hpp"
#include "ink.hpp"
#include "motion_window.hpp"
#include <chrono>
#include <future>
#include <cstring>
#include <cstdlib>
#include <iostream>

namespace forge {
using namespace gl;
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}
struct GpuMesh {
    Buffer nodes, triangles, attributes;
    void upload(const Hierarchy& h, int slot, bool orphan) {
        nodes.upload(slot, h.nodes, orphan);
        triangles.upload(slot + 1, h.triangles, orphan);
        attributes.upload(slot + 2, h.attrib, orphan);
        check("BVH upload");
    }
};
struct UploadSlot : Unique {
    MappedBuffer nodes, triangles, attributes, stage;
    Fence ready;
    size_t reserved() const {
        return nodes.capacity + triangles.capacity + attributes.capacity + stage.capacity;
    }
    void publish(const Hierarchy& h, const Stage& s) {
        nodes.upload(3, h.nodes);
        triangles.upload(4, h.triangles);
        attributes.upload(5, h.attrib);
        stage.publish(0, &s, sizeof(Stage), GL_UNIFORM_BUFFER);
        check("mapped pose upload");
    }
};
struct Timestamps : Unique {
    // Two per shutter phase (up to 15), a pair per optional field pass, then
    // post (60,61), aperture (62,63) and the profiled post steps (64..67).
    static constexpr int phases = 15, field = 2 * phases, post = 4 * phases;
    GLuint q[post + 10]{};
    int count = post + 10;
    explicit Timestamps(bool, bool) { glGenQueries(count, q); }
    ~Timestamps() { glDeleteQueries(count, q); }
    void stamp(int n) { glQueryCounter(q[n], GL_TIMESTAMP); }
    double pair(int n) { return span(n, n + 1); }
    double span(int n, int m) {
        unsigned long long a = 0, b = 0;
        glGetQueryObjectui64v(q[n], GL_QUERY_RESULT, &a);
        glGetQueryObjectui64v(q[m], GL_QUERY_RESULT, &b);
        return b >= a ? double(b - a) * 1.e-6 : 0.;
    }
};
// The diagnostic shader spreads writes across 1024 buckets. A carry from
// atomicAdd of the low word increments the high word. No 64-bit GL extension.
struct CounterBuffer {
    Buffer gpu;
    static constexpr int stride = 24;
    std::vector<u32> words;
    void reset() {
        words.assign(1024 * stride, 0);
        gpu.upload(7, words, true);
    }
    void read(RayCounts& totals) {
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, gpu.id);
        glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, ptrdiff_t(words.size() * sizeof(u32)), words.data());
        check("ray counter readback");
        totals = {};
        for (size_t j = 0; j < words.size(); j += stride) {
            for (size_t k = 0; k < totals.totals.size(); ++k) {
                size_t p = j + 2 * k;
                totals.totals[k] += words[p] | (std::uint64_t(words[p + 1]) << 32);
            }
            totals.stackPeak = std::max(totals.stackPeak, words[j + 22]);
        }
    }
};
struct Programs {
    Program trace, beam, reconstruct, finite, develop, skin, air;
    Program video;
    Hybrid hybrid;
    void init(const Options& o, bool masked, bool glass, bool guided) {
        std::string defs = "#define GGX_VISIBLE 1\n";
        if (o.capture) {
            defs += "#define FORGE_NEGATIVE 1\n";
            defs += "#define GROUP_A " + std::to_string(o.groupA) + "u\n";
            defs += "#define GROUP_B " + std::to_string(o.groupB) + "u\n";
        }
        if (o.path != Path::Reference)
            defs += "#define PACKED_LEAVES 1\n";
        if (o.localStack)
            defs += "#define LOCAL_STACK 1\n";
        if (masked)
            defs += "#define CUTOUT_SHADOW 1\n";
        if (glass)
            defs += "#define TINTED_SHADOW 1\n";
        if (guided)
            defs += "#define GUIDE_FILTER 1\n";
        if (o.quickEdges)
            defs += "#define QUICK_EDGES 1\n";
        if (o.detail)
            defs += "#define MATERIAL_DETAIL 1\n";
        if (o.sequence)
            defs += "#define LATIN_SAMPLING 1\n";
        if (o.effect == Effect::Horizon)
            defs += "#define HORIZON 1\n";
        if (o.effect == Effect::Jet)
            defs += "#define MUZZLE_VOLUME 1\n";
        if (o.effect == Effect::Embers)
            defs += "#define EMBERS 1\n";
        if (o.path == Path::Tiles) {
            defs += "#define STATIC_PREPASS 1\n#define TILING " + std::to_string(o.tile) + "\n";
            beam.compile(o.shaders, {"common.glsl", "beam.glsl"}, defs);
        }
        if (isRaster(o.path) || o.path == Path::Probe)
            hybrid.compile(o, defs);
        if (o.countRays)
            defs += "#define FORGE_COUNT_RAYS 1\n";
        if (o.path == Path::Probe) {
            trace.compile(o.shaders,
                          {"common.glsl", "intersect.glsl", "surface.glsl", "hybrid.glsl", "probe.glsl"},
                          defs);
        } else if (!isRaster(o.path)) {
            trace.compile(o.shaders,
                          {"common.glsl", "intersect.glsl", "surface.glsl", "effects.glsl", "trace.glsl"},
                          defs);
        }
        if (!guided)
            reconstruct.compile(o.shaders, {"reconstruct.glsl"},
                                o.denoise == Denoise::Off ? "#define RAW_ONLY 1\n" : "");
        finite.compile(o.shaders, {"finite.glsl"});
        develop.compile(o.shaders, {"develop.glsl"},
                        std::string(o.path == Path::Film ? "#define FILM_PRINT 1\n" : "") +
                            (o.p010 ? "#define OUTPUT_FORMAT rgba16f\n" : ""));
        if (o.path == Path::Film) {
            skin.compile(o.shaders, {"skin.glsl"});
            air.compile(o.shaders, {"air.glsl"});
        }
        if (o.nv12 || o.p010)
            video.compile(o.shaders, {o.p010 ? "p010.glsl" : "nv12.glsl"});
    }
};
void uploadTextures(const Context& context, World& world, Texture* banks, bool consume) {
    for (int i = 0; i < 6; i++) {
        auto& v = world.textures[i];
        const int count = int(v.size());
        // An absent 4096 bank used to reserve an unused 85 MiB mipmapped layer.
        // A complete one-pixel stand-in is sufficient for an unreferenced sampler.
        const int edge = count ? 128 << i : 1;
        if (count > context.maxLayers || edge > context.maxTexture)
            throw std::runtime_error("Texture bank exceeds driver limits");
        banks[i].make(i, edge, edge, GL_RGBA8, std::max(1, count), count != 0);
        for (int j = 0; j < count; j++)
            glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, j, edge, edge, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                            v[j].data());
        if (count)
            glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
        check("texture bank " + std::to_string(i));
        if (consume)
            std::vector<std::vector<u8>>().swap(v);
    }
}
void uniform(GLuint program, const char* name, int value) {
    GLint location = glGetUniformLocation(program, name);
    if (location >= 0)
        glUniform1i(location, value);
}
} // namespace
namespace {
struct LookField {
    const char* name;
    float FilmLook::* field;
    float on, off;
};
// Defaults for --path film, then for every other path and --look classic.
constexpr LookField lookFields[] = {
    {"ao", &FilmLook::ao, 1.f, 0.f},
    {"contact", &FilmLook::contact, 1.f, 0.f},
    {"air", &FilmLook::air, .25f, 0.f},
    {"haze", &FilmLook::haze, .36f, 1.f},
    {"skin", &FilmLook::skin, 1.f, 0.f},
    {"cream", &FilmLook::cream, 1.f, 0.f},
    {"cat", &FilmLook::cat, 1.f, 0.f},
    {"core", &FilmLook::core, 1.f, 0.f},
    {"flare", &FilmLook::flare, 1.f, 0.f},
    {"halation", &FilmLook::halation, 1.f, 0.f},
    {"grain", &FilmLook::grain, 1.f, 0.f},
    {"print", &FilmLook::print, 1.f, 0.f},
    {"mist", &FilmLook::mist, .5f, 1.f},
    {"vignette", &FilmLook::vignette, 1.f, 1.f},
    {"aberration", &FilmLook::aberration, 1.f, 1.f},
    {"anisotropy", &FilmLook::anisotropy, .45f, .45f},
    {"reach", &FilmLook::reach, 40.f, 40.f},
    {"smear", &FilmLook::smear, 1.f, 0.f},
};
} // namespace
FilmLook filmLook(const Options& o) {
    const bool on = o.path == Path::Film && !o.classic;
    FilmLook r = o.look;
    for (const auto& f : lookFields)
        if (r.*f.field < 0.f)
            r.*f.field = on ? f.on : f.off;
    // The film-only stages need the film path's buffers.
    if (o.path != Path::Film)
        r.ao = r.contact = r.air = r.skin = r.smear = 0.f, r.haze = 1.f;
    return r;
}
namespace {
// KEY=VALUE[,KEY=VALUE...] into the members of a look.
template <class Look, class Field, size_t N>
void parseFields(const std::string& flag, const std::string& text, Look& look, const Field (&known)[N]) {
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find(',', at);
        if (end == std::string::npos)
            end = text.size();
        const std::string item = text.substr(at, end - at);
        const size_t eq = item.find('=');
        if (eq == std::string::npos)
            throw std::runtime_error("Expected KEY=VALUE in " + flag + ", got " + item);
        const std::string key = item.substr(0, eq);
        float value = 0.f;
        try {
            size_t used = 0;
            value = std::stof(item.substr(eq + 1), &used);
            if (used != item.size() - eq - 1)
                throw std::runtime_error("trailing text");
        } catch (...) {
            throw std::runtime_error("Invalid number in " + flag + " " + item);
        }
        if (!(value >= 0.f && value <= 100.f))
            throw std::runtime_error(flag + " values must be in [0, 100]");
        bool found = false;
        for (const auto& f : known)
            if (key == f.name) {
                look.*f.field = value;
                found = true;
            }
        if (!found)
            throw std::runtime_error("Unknown " + flag + " control " + key);
        at = end + 1;
    }
}
struct InkField {
    const char* name;
    float InkLook::* field;
};
constexpr InkField inkFields[] = {
    {"line", &InkLook::line},     {"boil", &InkLook::boil},         {"tone", &InkLook::tone},
    {"patch", &InkLook::patch},   {"gap", &InkLook::gap},           {"rim", &InkLook::rim},
    {"shadow", &InkLook::shadow}, {"mist", &InkLook::mist},         {"bloom", &InkLook::bloom},
    {"grain", &InkLook::grain},   {"vignette", &InkLook::vignette}, {"hold", &InkLook::hold},
};
} // namespace
void parseLook(const std::string& text, FilmLook& look) {
    parseFields("--film", text, look, lookFields);
}
void parseInk(const std::string& text, InkLook& look) {
    parseFields("--ink", text, look, inkFields);
    if (look.hold < 1 || look.hold != std::floor(look.hold))
        throw std::runtime_error("--ink hold takes a whole number of frames from 1");
}
void checkShaders(const std::filesystem::path& dir) {
    Context context;
    context.initialize();
    Options o;
    o.shaders = dir;
    constexpr int variants = 19;
    for (int k = 0; k < variants; ++k) {
        o.path = k < 2 ? Path::Reference : k < 4 ? Path::Packed : Path::Tiles;
        o.tile = k == 5 ? 2 : k == 7 ? 8 : 4;
        o.detail = k != 1;
        o.quickEdges = k == 1 || k == 5;
        o.sequence = k == 2 || k == 5;
        o.denoise = k == 1 ? Denoise::Off : Denoise::Guided;
        o.effect = k == 2 || k == 7 ? Effect::Horizon
                   : k == 3         ? Effect::Embers
                   : k == 5         ? Effect::Jet
                                    : Effect::None;
        // Exercise both optional feature macros separately and together.
        o.countRays = k == 9 || k == 10 || k == 12;
        if (k == 8 || k == 10)
            o.capture = [](int, int, int, const Stage&, const std::vector<float>&) {};
        else
            o.capture = {};
        if (k == 8)
            o.path = Path::Packed;
        if (k == 9)
            o.path = Path::Reference;
        if (k >= 11) {
            o.path = Path::Hybrid;
            o.sequence = k == 12;
        }
        if (k == 13)
            o.path = Path::Probe;
        if (k == 14)
            o.path = Path::Mapped;
        if (k == 15) {
            o.path = Path::Gloss;
            o.effect = Effect::Horizon;
        }
        // The film path with traced shadows, with shadow maps, and with the plain print.
        if (k >= 16)
            o.path = Path::Film;
        o.classic = o.p010 = k == 18;
        o.nv12 = k == 17;
        Programs p;
        p.init(o, k != 0, k > 1 && k < 17, k == 3 || k == 6 || k == 10 || k == 12 || k == 15);
        std::cerr << "Shader variant " << k + 1 << "/" << variants << " linked\n";
    }
    checkInkShaders(dir);
    Program shared; // hands frames to an external denoiser
    shared.compile(dir, {"shared.glsl"});
}
void render(World& world, const Options& o, bool retainHdr, const Submit& submit) {
    const int w = o.width, h = o.height;
    if (w < 1 || h < 1 || w > 16384 || h > 16384 || int64_t(w) * h > 33554432 || o.spp < 1 || o.spp > 4096 ||
        o.shutter < 1 || o.shutter > Timestamps::phases || !(o.shutter & 1) || o.spp < o.shutter ||
        o.frames < 1 || o.fps < 1 || o.batch < 1 || o.rows < 0 || (o.rows % 8) ||
        !(o.tile == 2 || o.tile == 4 || o.tile == 8))
        throw std::runtime_error("Invalid render dimensions or sampling parameters");
    if (!o.frameIndices.empty() && o.frameIndices.size() != size_t(o.frames))
        throw std::runtime_error("Expected one index per requested frame");
    if (o.capture && (o.groupA & o.groupB))
        throw std::runtime_error("Light groups must be disjoint");
    if (o.capture && (o.effect == Effect::Embers || o.effect == Effect::Jet))
        throw std::runtime_error("Screen-space particles cannot be decomposed into lamp groups");
    const bool hybrid = isRaster(o.path);
    const bool useField = hybrid || o.path == Path::Probe;
    if (o.motionWindow && (!hybrid || o.motionWindow < 2 || o.motionWindow > 64 || !o.refit))
        throw std::runtime_error("Motion window requires hybrid and refit with a span of 2 to 64 frames");
    if (o.poseAhead && (!hybrid || o.capture))
        throw std::runtime_error("Pose prefetch requires hybrid");
    const bool video = o.nv12 || o.p010;
    if (video && ((o.nv12 && o.p010) || !o.videoSink || w % 4 || h % 2 || retainHdr || o.capture))
        throw std::runtime_error(
            "NV12 and P010 need a raw output sink, width divisible by 4 and even height");
    if (o.path == Path::Probe && o.effect != Effect::None)
        throw std::runtime_error("Probe control does not include screen effects");
    if (useField && o.capture)
        throw std::runtime_error("Negative output requires path tracing");
    validateAssets(world);
    if (o.path == Path::Ink) {
        if (retainHdr || o.capture || o.shutter != 1 || o.effect != Effect::None || o.motionWindow ||
            o.poseAhead)
            throw std::runtime_error(
                "Ink draws one moment per frame. This scene asks for shutter phases, a screen "
                "effect, HDR output or work ahead of the frame, which only the other paths have");
        return renderInk(world, o, submit);
    }
    Context context;
    context.initialize();
    if (w > context.maxTexture || h > context.maxTexture)
        throw std::runtime_error("Requested frame exceeds texture limit");
    if (video && h + h / 2 > context.maxTexture)
        throw std::runtime_error("Video height exceeds the driver's texture limit");
    if (o.path == Path::Film && context.computeImages < 8)
        throw std::runtime_error("The film path needs eight compute image units. Try --path hybrid-b");
    if (hybrid && (context.computeImages < 7 || context.maxLayers < Hybrid::layers * 3 ||
                   (shadowMaps(o.path) && context.maxLayers < 32 * 6)))
        throw std::runtime_error("Hybrid requires seven image units and sufficient array layers");
    const bool external =
        o.denoise == Denoise::OidnCpu || o.denoise == Denoise::OidnCuda || o.denoise == Denoise::OidnShared;
    const bool packed = o.path != Path::Reference;
    bool masked = false, glass = false;
    for (auto& m : world.materials) {
        masked |= (m.maps[0] >= 0 && m.cutoff > .001f) || m.kind == 9; // a glow casts no shadow
        glass |= m.kind == 3 || m.kind == 7;
    }
    CounterBuffer counters;
    if (o.countRays) {
        GLint perStage = 0, slots = 0;
        glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &perStage);
        glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &slots);
        if (std::min(perStage, slots) < 8)
            throw std::runtime_error("Ray counts require eight storage buffer bindings");
    }
    const FilmLook look = filmLook(o);
    Programs programs;
    programs.init(o, masked, glass, external);
    std::unique_ptr<Denoiser> denoiser;
    if (external)
        denoiser = std::make_unique<Denoiser>(o);
    Texture banks[6];
    uploadTextures(context, world, banks, o.consumeAssets);
    Buffer materials, stage;
    materials.upload(6, world.materials);
    GpuMesh fixed, moving;
    {
        Hierarchy h0;
        h0.build(world.fixed, world.materials, packed, o.builder);
        h0.releaseScratch();
        if (useField)
            programs.hybrid.initialize(o, world.fixed, &h0);
        if (o.consumeAssets)
            world.fixed = Mesh{};
        fixed.upload(h0, 0, false);
        std::cerr << "Static triangles " << h0.triangles.size() << " | nodes " << h0.nodes.size()
                  << " | depth " << h0.maxDepth << "\n";
    }
    Texture accum, info, guide, aa[2], result, hints, faults;
    Texture movie;
    accum.make(6, w, h, GL_RGBA32F);
    info.make(7, w, h, external ? GL_RGBA32F : GL_RGBA16F);
    guide.make(8, w, h, external ? GL_RGBA32F : GL_RGBA16F);
    aa[0].make(9, w, h, GL_RGBA16F, 0, true);
    if (!external && (o.denoise != Denoise::Off || look.cream > 0.f))
        aa[1].make(10, w, h, GL_RGBA16F);
    // Stills and NV12 share one 8-bit image. Only P010 needs the extra depth.
    result.make(11, w, h, o.p010 ? GL_RGBA16F : GL_RGBA8);
    const int wordPixels = o.p010 ? 2 : 4; // luma samples in one packed word
    if (video)
        movie.make(15, w / wordPixels, h + h / 2, GL_R32UI);
    if (programs.beam.id)
        hints.make(13, (w + o.tile - 1) / o.tile, (h + o.tile - 1) / o.tile, GL_R32I);
    faults.make(14, 1, 1, GL_R32UI);
    faults.image(4, GL_READ_WRITE);
    Texture lightLayers;
    std::vector<float> capturePlane;
    if (o.capture) {
        if (context.computeImages < 6 || context.maxLayers < 3)
            throw std::runtime_error("A negative requires six compute images and three array layers");
        lightLayers.make(15, w, h, GL_RGBA32F, 3);
        lightLayers.image(5, GL_READ_WRITE);
        capturePlane.resize(size_t(w) * h * 3);
    }
    const int rows = o.rows ? o.rows : (w > 1152 ? 272 : h);
    // Restrict work per dispatch on large frames. Auto never combines different shutter poses.
    const int batch = hybrid        ? 1
                      : o.autoBatch ? std::clamp(2097152 / (w * std::min(h, rows)), 1, 8)
                                    : o.batch;
    // The motion pass still reads the mesh of the phase before the current one.
    std::array<UploadSlot, 4> slots;
    size_t cursor = 0;
    Timestamps timer(useField, o.profileSteps);
    Result r;
    r.instrumented = o.countRays;
    r.usedField = useField;
    r.renderer = context.renderer;
    r.driver = context.version;
    r.rows = std::min(h, rows);
    r.batch = std::min(batch, (o.spp + o.shutter - 1) / o.shutter);
    const size_t videoBytes = o.videoBytes();
    std::vector<u8> output;
    if (video)
        output.resize(videoBytes);
    else
        r.rgba.resize(size_t(w) * h * 4);
    if (retainHdr)
        r.accum.resize(r.rgba.size());
    Hierarchy live;
    Pose pose;
    Stage center;
    // One writer, no GL on this thread. When the central pose is built ahead it uses
    // the same storage already copied to the driver. No extra hierarchy or mesh.
    MotionWindow motion;
    motion.window = o.motionWindow;
    // In A the field only walks the fixed tree. Alpha holes and bent rays can
    // still require a dynamic continuation, so retain the tree in either case.
    r.rasterOnly =
        o.motionWindow && o.path == Path::Mapped && !masked && !glass && o.effect != Effect::Horizon;
    struct Prep {
        double ms, build, ratio;
        bool updated, cached, rejected;
    };
    auto prepare = [&](int index, int sub) {
        auto prep = Clock::now();
        if (sub && o.restage) {
            // Held geometry is already in live and the same GL storage. Keep
            // camera, lighting, focus and time continuous over the exposure.
            o.restage(pose, shutterTime(sub, o.shutter, index, o.exposureTime));
            validateStage(pose.stage);
            return Prep{elapsed(prep), 0., 1., false, false, false};
        }
        pose.stage = Stage{};
        pose.moving.faces.clear();
        pose.moving.vertices.clear();
        world.animate(pose, shutterTime(sub, o.shutter, index, o.exposureTime) / o.fps);
        validateStage(pose.stage);
        auto build = Clock::now();
        bool updated = false;
        if (r.rasterOnly)
            live.rasterOnly(pose.moving, world.materials);
        else if (motion.window)
            updated = motion.prepare(live, pose.moving, world.materials, o.builder, index, sub);
        else if (o.refit && sub > 0 && live.refit(pose.moving, world.materials, packed))
            updated = true;
        else
            live.build(pose.moving, world.materials, packed, o.builder);
        const double buildMs = elapsed(build);
        return Prep{elapsed(prep), buildMs, motion.ratio, updated, motion.refreshed, motion.forced};
    };
    std::future<Prep> ahead;
    for (int frame = 0; frame < o.frames; ++frame) {
        auto t = Clock::now();
        r.index = o.frameIndices.empty() ? o.start + frame : o.frameIndices[frame];
        r.cpuMs = r.buildMs = r.uploadMs = r.fenceMs = r.readMs = 0;
        r.uploaded = r.reserved = r.triangles = r.nodes = 0;
        r.launches = r.flushes = r.waits = r.refits = 0;
        r.prepWaitMs = r.pipeWaitMs = 0.;
        // Bound the amount of outstanding work even when long, single-frame
        // captures have no host readbacks between phases. A flush alone does
        // not wait for retirement. Keep one block of overlap across the fence.
        Fence progress;
        constexpr std::uint64_t interval = 32ull << 20;
        std::uint64_t submitted = 0;
        r.mapFaces = r.bakes = r.probePaths = r.rasterPasses = 0;
        r.bakeMs = 0;
        std::array<bool, Timestamps::phases> rebaked{};
        r.throttleMs = 0;
        r.queueChecks = r.queueWaits = 0;
        if (o.countRays)
            counters.reset();
        glClearTexImage(faults.id, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
        accum.image(0, GL_READ_WRITE);
        info.image(1, GL_READ_WRITE);
        guide.image(2, GL_READ_WRITE);
        int nextSample = 0;
        for (int sub = 0; sub < o.shutter; ++sub) {
            // Generate the next pose before touching the prior dispatch's buffers.
            auto waiting = Clock::now();
            Prep work = ahead.valid() ? ahead.get() : prepare(r.index, sub);
            r.prepWaitMs += elapsed(waiting);
            if (sub == 0) {
                center = pose.stage;
                r.reusing = work.cached;
                r.rejected = work.rejected;
                r.ratio = work.ratio;
            }
            if (work.updated)
                ++r.refits;
            r.buildMs += work.build;
            r.cpuMs += work.ms;
            r.triangles += live.triangles.size();
            r.nodes += live.nodes.size();
            const bool publishMesh = !sub || !o.restage || o.ring;
            r.uploaded += sizeof(Stage);
            if (publishMesh)
                r.uploaded +=
                    live.nodes.size() * sizeof(Node) + live.triangles.size() * (sizeof(Tri) + sizeof(Data));
            auto transfer = Clock::now();
            auto& current = slots[cursor];
            if (o.ring) {
                auto& before = slots[(cursor + slots.size() - 1) % slots.size()];
                programs.hybrid.follow(sub ? before.triangles.id : 0, work.updated);
                // This slot was last read by the phase after its own.
                const bool late = slots[(cursor + 1) % slots.size()].ready.acquire();
                if (current.ready.acquire() || late) {
                    r.fenceMs += elapsed(transfer);
                    ++r.waits;
                }
                current.publish(live, pose.stage);
            } else {
                if (publishMesh)
                    moving.upload(live, 3, packed);
                stage.put(0, &pose.stage, sizeof(Stage), packed, GL_UNIFORM_BUFFER);
            }
            r.uploadMs += elapsed(transfer);
            timer.stamp(2 * sub);
            if (useField) {
                timer.stamp(Timestamps::field + 2 * sub);
                if (programs.hybrid.prepare(pose.stage, o.ring ? current.stage.id : stage.id)) {
                    rebaked[sub] = true;
                    ++r.bakes;
                    r.probePaths += Hybrid::paths;
                }
                timer.stamp(Timestamps::field + 1 + 2 * sub);
            }
            if (programs.beam.id) {
                programs.beam.use();
                hints.image(3);
                dispatch(hints.w, hints.h);
                hints.image(3, GL_READ_ONLY);
            }
            if (!hybrid) {
                programs.trace.use();
                if (o.path == Path::Probe)
                    programs.hybrid.bindVolume();
                if (external)
                    glUniform1i(1, o.spp);
                glUniform1i(3, int(live.triangles.size()));
            }
            const int begin = nextSample;
            const int end = begin + shutterSamples(sub, o.shutter, o.spp);
            nextSample = end;
            if (o.capture)
                glUniform1i(6, begin);
            auto throttle = [&](std::uint64_t samples) {
                submitted += samples;
                if (submitted < interval)
                    return;
                auto tick = Clock::now();
                if (progress.handle) {
                    ++r.queueChecks;
                    if (progress.acquire())
                        ++r.queueWaits;
                }
                progress.signal();
                submitted = 0;
                r.throttleMs += elapsed(tick);
            };
            for (int j = begin; j < end; j += batch) {
                if (hybrid) {
                    programs.hybrid.draw(o, pose.stage, live, j, sub, rows, j == begin, info, r);
                    throttle(std::uint64_t(w) * h);
                    continue;
                }
                glUniform1i(0, j);
                glUniform1i(5, std::min(j + batch, end));
                for (int y = 0; y < h; y += rows) {
                    glUniform1i(4, y);
                    glDispatchCompute((w + 7) / 8, (std::min(rows, h - y) + 7) / 8, 1);
                    ++r.launches;
                    throttle(std::uint64_t(w) * std::min(h - y, rows) * std::min(batch, end - j));
                    if (rows < h && !o.phaseFlush) {
                        ++r.flushes;
                        glFlush();
                    }
                }
                glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
            }
            timer.stamp(2 * sub + 1);
            if (o.capture) {
                glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
                // The cumulative beauty preserves every bit of the final RGB sum.
                // Lamp and emission layers are independent sums within this phase.
                for (int layer = 0; layer < 4; ++layer) {
                    if (!layer) {
                        accum.read(capturePlane.data(), GL_RGB, GL_FLOAT);
                    } else {
                        // Read just this slice. Keep the CPU staging budget to a single RGB plane.
                        glGetTextureSubImage(lightLayers.id, 0, 0, 0, layer - 1, w, h, 1, GL_RGB, GL_FLOAT,
                                             GLsizei(capturePlane.size() * sizeof(float)),
                                             capturePlane.data());
                    }
                    check("negative readback");
                    o.capture(r.index, sub, layer, pose.stage, capturePlane);
                }
            }
            if (o.ring) {
                current.ready.signal();
                cursor = (cursor + 1) % slots.size();
            }
            if (o.shutter > 1 || o.phaseFlush) {
                ++r.flushes;
                glFlush();
            }
        }
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT |
                        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        if (o.poseAhead && frame + 1 < o.frames) {
            const int next = o.frameIndices.empty() ? o.start + frame + 1 : o.frameIndices[frame + 1];
            ahead = std::async(std::launch::async, prepare, next, 0);
        }
        timer.stamp(Timestamps::post);
        // Depth, focus and screen-space lights must all refer to the central phase.
        if (o.shutter > 1)
            stage.put(0, &center, sizeof(Stage), true, GL_UNIFORM_BUFFER);
        if (hybrid) {
            timer.stamp(Timestamps::post + 2);
            programs.hybrid.join(accum, guide);
            programs.hybrid.develop(accum, guide, info, aa[1], center.rows[2].w <= 0.f);
            timer.stamp(Timestamps::post + 3);
            timer.stamp(Timestamps::post + 8);
            programs.hybrid.march(o, r.index);
            timer.stamp(Timestamps::post + 9);
            accum.image(0, GL_READ_WRITE);
        }
        if (o.profileSteps)
            timer.stamp(Timestamps::post + 4);
        if (external)
            denoiser->apply(accum, guide, info, aa[0]);
        else {
            programs.reconstruct.use();
            uniform(programs.reconstruct.id, "samples", o.spp);
            glUniform1f(2, look.cream > 0.f ? 1.f : 0.f);
            const int passes = o.denoise == Denoise::Off ? 1 : 5;
            for (int j = 0; j < passes; j++) {
                if (j == 4 && look.skin > 0.f && programs.skin.id) {
                    // Subsurface scattering on the demodulated irradiance.
                    programs.skin.use();
                    glUniform1f(1, look.skin);
                    for (int a = 0; a < 2; ++a) {
                        glUniform1i(0, a);
                        aa[a == 0 ? 0 : 1].image(0);
                        aa[a == 0 ? 1 : 0].unit(12);
                        dispatch(w, h);
                    }
                    programs.reconstruct.use();
                    uniform(programs.reconstruct.id, "samples", o.spp);
                    glUniform1f(2, look.cream > 0.f ? 1.f : 0.f);
                }
                glUniform1i(0, j);
                aa[j % 2].image(0);
                if (j)
                    aa[(j - 1) % 2].unit(12);
                dispatch(w, h);
            }
        }
        if (o.profileSteps)
            timer.stamp(Timestamps::post + 5);
        if (hybrid && look.air > 0.f && programs.air.id) {
            programs.air.use();
            glUniform1f(0, std::max(1.f, look.reach));
            glUniform1f(1, programs.hybrid.layered() ? 1.f : 0.f);
            aa[0].image(0, GL_READ_WRITE);
            dispatch(w, h);
        }
        programs.finite.use();
        aa[0].image(0, GL_READ_WRITE);
        dispatch(w, h);
        aa[0].unit(9);
        glGenerateMipmap(GL_TEXTURE_2D);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
        programs.develop.use();
        // A dropped dispatch or stale readback must never silently become
        // a valid (possibly all-black) still. Opaque alpha marks each write.
        glClearTexImage(result.id, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        result.image(0);
        glUniform1i(0, r.index);
        if (o.path == Path::Film) {
            glUniform4f(1, look.print, look.halation, look.flare, look.grain);
            glUniform4f(2, look.mist, look.vignette, look.aberration, programs.hybrid.layered() ? 1.f : 0.f);
        }
        dispatch(w, h);
        if (o.profileSteps)
            timer.stamp(Timestamps::post + 6);
        if (video) {
            programs.video.use();
            glClearTexImage(movie.id, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
            result.image(0, GL_READ_ONLY);
            movie.image(1);
            faults.image(4, GL_READ_WRITE);
            dispatch(w / wordPixels, h / 2);
        }
        timer.stamp(Timestamps::post + 1);
        // Blocking readback is the frame fence. Fetch timestamps only once the work has retired.
        auto read = Clock::now();
        if (video) {
            output.front() = output.back() = 0;
            movie.read(output.data(), GL_RED_INTEGER, GL_UNSIGNED_INT);
            // Limited range never stores a zero: any byte of NV12, the high byte of
            // P010. A missing workgroup cannot pass. The shader has checked alpha.
            bool hole = false;
            if (o.p010)
                for (size_t j = 1; j < output.size() && !hole; j += 2)
                    hole = !output[j];
            else
                hole = std::memchr(output.data(), 0, output.size()) != nullptr;
            if (hole)
                throw std::runtime_error("Incomplete video frame " + std::to_string(r.index));
            r.deliveryBytes = output.size();
        } else {
            r.rgba[3] = r.rgba.back() = 0;
            result.read(r.rgba.data());
            r.deliveryBytes = r.rgba.size();
        }
        unsigned repaired = 0;
        faults.read(&repaired, GL_RED_INTEGER, GL_UNSIGNED_INT);
        if (o.profileSteps)
            timer.stamp(Timestamps::post + 7);
        if (repaired)
            throw std::runtime_error("Non-finite samples detected: " + std::to_string(repaired));
        if (o.countRays) {
            counters.read(r.rays);
            if (r.rays.totals[0] != (hybrid ? 0 : std::uint64_t(w) * h * o.spp))
                throw std::runtime_error("Unexpected number of primary rays");
        }
        check("frame readback");
        for (size_t i = 3; i < r.rgba.size(); i += 4)
            if (r.rgba[i] != 255)
                throw std::runtime_error("Incomplete GPU frame " + std::to_string(r.index) + " at pixel " +
                                         std::to_string(i / 4) + ". Try --batch 1 --rows 64");
        r.readMs = elapsed(read);
        if (o.finishPixels)
            o.finishPixels(video ? output : r.rgba);
        r.elapsedMs = elapsed(t);
        if (o.ring) {
            for (const auto& slot : slots)
                r.reserved += slot.reserved();
        } else {
            r.reserved = moving.nodes.capacity + moving.triangles.capacity + moving.attributes.capacity +
                         stage.capacity;
        }
        r.rayMs = 0;
        for (int sub = 0; sub < o.shutter; ++sub) {
            r.rayMs += timer.pair(sub * 2);
            if (rebaked[sub])
                r.bakeMs += timer.pair(Timestamps::field + 2 * sub);
        }
        r.postMs = timer.pair(Timestamps::post);
        if (o.profileSteps) {
            // readback_ms also includes waiting for any work still queued.
            // This span begins *after* the post passes on the GPU timeline.
            constexpr int P = Timestamps::post;
            r.filterMs = timer.pair(P + 4);
            r.gradeMs = timer.pair(P + 5);
            r.convertMs = video ? timer.span(P + 6, P + 1) : 0.;
            r.downloadMs = timer.span(P + 1, P + 7);
        }
        if (hybrid) {
            programs.hybrid.collect(r);
            r.lensMs = timer.pair(Timestamps::post + 2);
            r.airMs = timer.pair(Timestamps::post + 8);
        }
        if (retainHdr) {
            accum.read(r.accum.data(), GL_RGBA, GL_FLOAT);
            check("HDR readback");
            for (auto a : r.accum)
                if (!std::isfinite(a))
                    throw std::runtime_error("Invalid HDR readback");
        }
        if (video) {
            auto handoff = Clock::now();
            o.videoSink(output);
            if (output.size() != videoBytes)
                throw std::runtime_error("Invalid replacement video buffer");
            r.pipeWaitMs = elapsed(handoff);
        }
        submit(r);
    }
}
} // namespace forge
