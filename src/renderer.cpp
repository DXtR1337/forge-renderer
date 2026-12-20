#include "renderer.hpp"
#include "bvh.hpp"
#include "denoise.hpp"
#include "gl.hpp"
#include <chrono>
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
    GLuint q[20]{};
    Timestamps() { glGenQueries(20, q); }
    ~Timestamps() { glDeleteQueries(20, q); }
    void stamp(int n) { glQueryCounter(q[n], GL_TIMESTAMP); }
    double pair(int n) {
        unsigned long long a = 0, b = 0;
        glGetQueryObjectui64v(q[n], GL_QUERY_RESULT, &a);
        glGetQueryObjectui64v(q[n + 1], GL_QUERY_RESULT, &b);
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
    Program trace, beam, reconstruct, finite, develop;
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
        if (o.countRays)
            defs += "#define FORGE_COUNT_RAYS 1\n";
        trace.compile(o.shaders,
                      {"common.glsl", "intersect.glsl", "surface.glsl", "effects.glsl", "trace.glsl"}, defs);
        if (!guided)
            reconstruct.compile(o.shaders, {"reconstruct.glsl"},
                                o.denoise == Denoise::Off ? "#define RAW_ONLY 1\n" : "");
        finite.compile(o.shaders, {"finite.glsl"});
        develop.compile(o.shaders, {"develop.glsl"});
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
void checkShaders(const std::filesystem::path& dir) {
    Context context;
    context.initialize();
    Options o;
    o.shaders = dir;
    constexpr int variants = 11;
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
        o.countRays = k >= 9;
        if (k == 8 || k == 10)
            o.capture = [](int, int, int, const Stage&, const std::vector<float>&) {};
        else
            o.capture = {};
        if (k == 8)
            o.path = Path::Packed;
        if (k == 9)
            o.path = Path::Reference;
        Programs p;
        p.init(o, k != 0, k > 1, k == 3 || k == 6 || k == 10);
        std::cerr << "Shader variant " << k + 1 << "/" << variants << " linked\n";
    }
}
void render(World& world, const Options& o, bool retainHdr, const Submit& submit) {
    const int w = o.width, h = o.height;
    if (w < 1 || h < 1 || w > 16384 || h > 16384 || int64_t(w) * h > 33554432 || o.spp < 1 || o.spp > 4096 ||
        o.shutter < 1 || o.shutter > 9 || !(o.shutter & 1) || o.spp < o.shutter || o.frames < 1 ||
        o.fps < 1 || o.batch < 1 || o.rows < 0 || (o.rows % 8) ||
        !(o.tile == 2 || o.tile == 4 || o.tile == 8))
        throw std::runtime_error("Invalid render dimensions or sampling parameters");
    if (!o.frameIndices.empty() && o.frameIndices.size() != size_t(o.frames))
        throw std::runtime_error("Expected one index per requested frame");
    if (o.capture && (o.groupA & o.groupB))
        throw std::runtime_error("Light groups must be disjoint");
    if (o.capture && (o.effect == Effect::Embers || o.effect == Effect::Jet))
        throw std::runtime_error("Screen-space particles cannot be decomposed into lamp groups");
    validateAssets(world);
    Context context;
    context.initialize();
    if (w > context.maxTexture || h > context.maxTexture)
        throw std::runtime_error("Requested frame exceeds texture limit");
    const bool external = o.denoise == Denoise::OidnCpu || o.denoise == Denoise::OidnCuda;
    const bool packed = o.path != Path::Reference;
    bool masked = false, glass = false;
    for (auto& m : world.materials) {
        masked |= m.maps[0] >= 0 && m.cutoff > .001f;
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
        if (o.consumeAssets)
            world.fixed = Mesh{};
        fixed.upload(h0, 0, false);
        std::cerr << "Static triangles " << h0.triangles.size() << " | nodes " << h0.nodes.size()
                  << " | depth " << h0.maxDepth << "\n";
    }
    Texture accum, info, guide, aa[2], result, hints, faults;
    accum.make(6, w, h, GL_RGBA32F);
    info.make(7, w, h, external ? GL_RGBA32F : GL_RGBA16F);
    guide.make(8, w, h, external ? GL_RGBA32F : GL_RGBA16F);
    aa[0].make(9, w, h, GL_RGBA16F, 0, true);
    if (!external && o.denoise != Denoise::Off)
        aa[1].make(10, w, h, GL_RGBA16F);
    result.make(11, w, h, GL_RGBA8);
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
    const int batch = o.autoBatch ? std::clamp(2097152 / (w * std::min(h, rows)), 1, 8) : o.batch;
    std::array<UploadSlot, 3> slots;
    size_t cursor = 0;
    Timestamps timer;
    Result r;
    r.renderer = context.renderer;
    r.driver = context.version;
    r.rows = std::min(h, rows);
    r.batch = std::min(batch, (o.spp + o.shutter - 1) / o.shutter);
    r.rgba.resize(size_t(w) * h * 4);
    if (retainHdr)
        r.accum.resize(r.rgba.size());
    Hierarchy live;
    Pose pose;
    Stage center;
    for (int frame = 0; frame < o.frames; ++frame) {
        auto t = Clock::now();
        r.index = o.frameIndices.empty() ? o.start + frame : o.frameIndices[frame];
        r.cpuMs = r.buildMs = r.uploadMs = r.fenceMs = r.readMs = 0;
        r.uploaded = r.reserved = r.triangles = r.nodes = 0;
        r.launches = r.flushes = r.waits = r.refits = 0;
        // Bound the amount of outstanding work even when long, single-frame
        // captures have no host readbacks between phases. A flush alone does
        // not wait for retirement. Keep one block of overlap across the fence.
        Fence progress;
        constexpr std::uint64_t interval = 32ull << 20;
        std::uint64_t submitted = 0;
        r.throttleMs = 0;
        r.queueChecks = r.queueWaits = 0;
        if (o.countRays)
            counters.reset();
        glClearTexImage(faults.id, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
        accum.image(0, GL_READ_WRITE);
        info.image(1, external ? GL_READ_WRITE : GL_WRITE_ONLY);
        guide.image(2, external ? GL_READ_WRITE : GL_WRITE_ONLY);
        int nextSample = 0;
        for (int sub = 0; sub < o.shutter; ++sub) {
            // Generate the next pose before touching the prior dispatch's buffers.
            auto prep = Clock::now();
            pose.stage = Stage{};
            pose.moving.faces.clear();
            pose.moving.vertices.clear();
            world.animate(pose, shutterTime(sub, o.shutter, r.index, o.exposureTime) / o.fps);
            validateStage(pose.stage);
            if (sub == 0)
                center = pose.stage;
            auto build = Clock::now();
            // The central phase is always rebuilt so a resumed frame has the same topology.
            if (o.refit && sub > 0 && live.refit(pose.moving, world.materials, packed))
                ++r.refits;
            else
                live.build(pose.moving, world.materials, packed, o.builder);
            r.buildMs += elapsed(build);
            r.cpuMs += elapsed(prep);
            r.triangles += live.triangles.size();
            r.nodes += live.nodes.size();
            r.uploaded += live.nodes.size() * sizeof(Node) +
                          live.triangles.size() * (sizeof(Tri) + sizeof(Data)) + sizeof(Stage);
            auto transfer = Clock::now();
            auto& current = slots[cursor];
            if (o.ring) {
                if (current.ready.acquire()) {
                    r.fenceMs += elapsed(transfer);
                    ++r.waits;
                }
                current.publish(live, pose.stage);
            } else {
                moving.upload(live, 3, packed);
                stage.put(0, &pose.stage, sizeof(Stage), packed, GL_UNIFORM_BUFFER);
            }
            r.uploadMs += elapsed(transfer);
            timer.stamp(2 * sub);
            if (programs.beam.id) {
                programs.beam.use();
                hints.image(3);
                dispatch(hints.w, hints.h);
                hints.image(3, GL_READ_ONLY);
            }
            programs.trace.use();
            if (external)
                glUniform1i(1, o.spp);
            glUniform1i(3, int(live.triangles.size()));
            const int begin = nextSample;
            const int end = begin + shutterSamples(sub, o.shutter, o.spp);
            nextSample = end;
            if (o.capture)
                glUniform1i(6, begin);
            for (int j = begin; j < end; j += batch) {
                glUniform1i(0, j);
                glUniform1i(5, std::min(j + batch, end));
                for (int y = 0; y < h; y += rows) {
                    glUniform1i(4, y);
                    glDispatchCompute((w + 7) / 8, (std::min(rows, h - y) + 7) / 8, 1);
                    ++r.launches;
                    submitted += std::uint64_t(w) * std::min(h - y, rows) * std::min(batch, end - j);
                    if (submitted >= interval) {
                        auto tick = Clock::now();
                        if (progress.handle) {
                            ++r.queueChecks;
                            if (progress.acquire())
                                ++r.queueWaits;
                        }
                        progress.signal();
                        submitted = 0;
                        r.throttleMs += elapsed(tick);
                    }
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
                                             GLsizei(capturePlane.size() * sizeof(float)), capturePlane.data());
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
        timer.stamp(18);
        // Depth, focus and screen-space lights must all refer to the central phase.
        if (o.shutter > 1)
            stage.put(0, &center, sizeof(Stage), true, GL_UNIFORM_BUFFER);
        if (external)
            denoiser->apply(accum, guide, info, aa[0]);
        else {
            programs.reconstruct.use();
            uniform(programs.reconstruct.id, "samples", o.spp);
            const int passes = o.denoise == Denoise::Off ? 1 : 5;
            for (int j = 0; j < passes; j++) {
                glUniform1i(0, j);
                aa[j % 2].image(0);
                if (j)
                    aa[(j - 1) % 2].unit(12);
                dispatch(w, h);
            }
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
        dispatch(w, h);
        timer.stamp(19);
        // Blocking readback is the frame fence. Fetch timestamps only once the work has retired.
        auto read = Clock::now();
        r.rgba[3] = r.rgba.back() = 0;
        result.read(r.rgba.data());
        unsigned repaired = 0;
        faults.read(&repaired, GL_RED_INTEGER, GL_UNSIGNED_INT);
        if (repaired)
            throw std::runtime_error("Non-finite samples detected: " + std::to_string(repaired));
        if (o.countRays) {
            counters.read(r.rays);
            if (r.rays.totals[0] != std::uint64_t(w) * h * o.spp)
                throw std::runtime_error("Unexpected number of primary rays");
        }
        check("frame readback");
        for (size_t i = 3; i < r.rgba.size(); i += 4)
            if (r.rgba[i] != 255)
                throw std::runtime_error("Incomplete GPU frame " + std::to_string(r.index) +
                                         " at pixel " + std::to_string(i / 4) + ". Try --batch 1 --rows 64");
        r.readMs = elapsed(read);
        r.elapsedMs = elapsed(t);
        if (o.ring) {
            for (const auto& slot : slots)
                r.reserved += slot.reserved();
        } else {
            r.reserved = moving.nodes.capacity + moving.triangles.capacity + moving.attributes.capacity +
                         stage.capacity;
        }
        r.rayMs = 0;
        for (int sub = 0; sub < o.shutter; ++sub)
            r.rayMs += timer.pair(sub * 2);
        r.postMs = timer.pair(18);
        if (retainHdr) {
            accum.read(r.accum.data(), GL_RGBA, GL_FLOAT);
            check("HDR readback");
            for (auto a : r.accum)
                if (!std::isfinite(a))
                    throw std::runtime_error("Invalid HDR readback");
        }
        submit(r);
    }
}
} // namespace forge
