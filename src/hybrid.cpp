// SPDX-License-Identifier: MIT
#include "hybrid.hpp"
#include <algorithm>
#include <cstring>

namespace forge::gl {
void Hybrid::Pass::compile(const std::filesystem::path& dir, const std::string& defs,
                           const std::string& role) {
    program.compile(dir,
                    {"common.glsl", "intersect.glsl", "surface.glsl", "effects.glsl", "hybrid.glsl",
                     "mapped.glsl", "hybrid_trace.glsl"},
                    defs + "#define PASS_" + role + " 1\n");
    auto slot = [&](const char* name) { return glGetUniformLocation(program.id, name); };
    first = slot("firstSample");
    count = slot("spp");
    live = slot("moving");
    row = slot("originRow");
    sensor = slot("sensor");
    low = slot("volumeLow");
    span = slot("volumeSpan");
    sphere = slot("sphere");
    uniformLighting = slot("uniformLighting");
}
void Hybrid::compile(const Options& o, const std::string& definitions) {
    std::string defs = definitions + "#define PROBE_DIRECTIONS " + std::to_string(directions) + "\n";
    bake.compile(o.shaders, {"common.glsl", "intersect.glsl", "surface.glsl", "field.glsl"}, defs);
    if (!isRaster(o.path))
        return;
    GLint blocks = 0;
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &blocks);
    if (blocks < 2)
        throw std::runtime_error("Hybrid requires two vertex storage blocks");
    screen.compile(o.shaders, {"raster.glsl"}, "", true);
    lens.compile(o.shaders, {"hybrid_lens.glsl"});
    // Keep the five physical thin-lens samples in the reference variants.
    // The movie path integrates the residual aperture after reflection reuse.
    pupil = o.path == Path::Film ? std::clamp(.43f + float(o.spp) * .032f, .43f, 1.f) : 1.f;
    if (o.path == Path::Film) {
        GLint perStage = 0, slots = 0;
        glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &perStage);
        glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &slots);
        ticketBinding = o.countRays ? 8 : 7;
        if (std::min(perStage, slots) <= ticketBinding)
            throw std::runtime_error(
                "Not enough storage bindings for film. Disable counters or use hybrid-b");
        defs += "#define EXPOSURE_CACHE 1\n#define TICKET_SLOT " + std::to_string(ticketBinding) + "\n";
    }
    // A depth map cannot represent the colour and thickness of several
    // panes. Use Forge's existing tinted shadow traversal for this scene.
    const bool panes = definitions.find("TINTED_SHADOW") != std::string::npos;
    cutouts = panes || definitions.find("CUTOUT_SHADOW") != std::string::npos;
    if (shadowMaps(o.path) && !panes) {
        glGetIntegerv(GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS, &blocks);
        if (definitions.find("CUTOUT_SHADOW") != std::string::npos && blocks < 3)
            throw std::runtime_error("Cutout maps require three fragment storage blocks");
        shadow.compile(o.shaders, {"shadow.glsl"}, definitions, true);
        defs += "#define HYBRID_MAPS 1\n";
    }
    if (o.countRays)
        defs += "#define FORGE_COUNT_RAYS 1\n";
    surface.compile(o.shaders, defs, "SURFACE");
    direct.compile(o.shaders, defs, "DIRECT");
    if (o.path != Path::Film)
        diffuse.compile(o.shaders, defs, "PROBES");
    if (o.path != Path::Mapped)
        reflection.compile(o.shaders, defs, "GLOSS");
    resolve.compile(o.shaders, defs, "RESOLVE");
    if (o.path == Path::Film) {
        select.compile(o.shaders, defs, "SELECT");
        smoothX.compile(o.shaders, defs, "BLUR_X");
        smoothY.compile(o.shaders, defs, "BLUR_Y");
    }
}

void Hybrid::bindVolume() const {
    glUniform4f(9, low.x, low.y, low.z, 0.f);
    glUniform4f(10, span.x, span.y, span.z, 0.f);
}

void Hybrid::initialize(const Options& o, const Mesh& fixed) {
    int w = o.width, h = o.height;
    fixedCount = int(fixed.faces.size());
    // Frame-independent robust bounds. A handful of distant backdrop vertices
    // should not spend most of the probe budget on an empty part of the set.
    const auto& points = fixed.vertices;
    const size_t count = std::min<size_t>(points.size(), 4096);
    V high{};
    std::vector<float> positions(count);
    for (int axis = 0; axis < 3; ++axis) {
        for (size_t j = 0; j < count; ++j)
            positions[j] = points[j * points.size() / count].p[axis];
        std::sort(positions.begin(), positions.end());
        low[axis] = count ? positions[count / 50] : -1.f;
        high[axis] = count ? positions[count - 1 - count / 50] : 1.f;
    }
    V centre = (high + low) * .5f;
    float thickness = std::max(.05f, .18f * length(high - low));
    span = larger((high - low) * 1.25f, {thickness, thickness, thickness});
    low = centre - span * .5f;
    GLint maxViewport[2]{};
    glGetIntegerv(0x0d3a, maxViewport); // GL_MAX_VIEWPORT_DIMS
    if (w > maxViewport[0] || h > maxViewport[1])
        throw std::runtime_error("Hybrid viewport exceeds driver limits");
    // 12 is an array sampler. Reconstruction reuses only its 2D binding.
    irradiance.make(12, cols, rows, GL_RGBA32F, layers * 3);
    if (!screen.id)
        return;
    for (const auto& v : points)
        bounds.add(v.p);
    timestamps.resize(size_t(o.spp) * 8);
    glGenQueries(GLsizei(timestamps.size()), timestamps.data());
    side = std::clamp(((w + 1) / 2 + 127) / 128 * 128, 128, 1024);
    side = side * 5 / 4; // preserve texel density in the padded projection
    if (shadow.id)
        glGenFramebuffers(1, &shadowFbo);
    if (o.path == Path::Film) {
        response.make(15, w, h, GL_RGBA32UI);
        primary.make(15, w, h, GL_RGBA32UI);
        // Dispatch header and at most one continuation per visible pixel.
        tickets.put(ticketBinding, nullptr, sizeof(u32) * (4 + size_t(w) * h), true);
    }
    normals.make(15, w, h, GL_RGBA32UI);
    properties.make(15, w, h, GL_RGBA32UI);
    filmSample.make(15, w, h, GL_RGBA32F);
    visibility.make(13, w, h, GL_RGBA32F);
    depth.make(14, w, h, GL_DEPTH_COMPONENT32F);
    glGenVertexArrays(1, &vao);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, visibility.id, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth.id, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Hybrid visibility framebuffer is incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, w, h);
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glDepthFunc(GL_GREATER);
    glEnable(GL_DEPTH_TEST);
    check("hybrid setup");
}
Hybrid::~Hybrid() {
    if (!timestamps.empty())
        glDeleteQueries(GLsizei(timestamps.size()), timestamps.data());
    if (shadowFbo)
        glDeleteFramebuffers(1, &shadowFbo);
    if (fbo)
        glDeleteFramebuffers(1, &fbo);
    if (vao)
        glDeleteVertexArrays(1, &vao);
}

bool Hybrid::prepare(const Stage& stage, GLuint active) {
    // Drop camera pose, clock, post settings and unused lamps. A resumed
    // frame must see the same field even with a different first camera.
    Stage env{};
    for (int i : {4, 5, 6, 9, 10, 11, 12})
        env.rows[i] = stage.rows[i];
    env.rows[7].xyz.x = stage.rows[7].xyz.x;
    env.rows[8].xyz.z = stage.rows[8].xyz.z;
    int lights = int(stage.rows[8].xyz.z);
    std::copy_n(stage.rows.begin() + 16, 4 * lights, env.rows.begin() + 16);
    if (prepared && std::memcmp(&key, &env, sizeof(Stage)) == 0)
        return false;
    key = env;
    environment.put(0, &key, sizeof(key), true, GL_UNIFORM_BUFFER);
    bake.use();
    bindVolume();
    if (prepared)
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    irradiance.image(3);
    glDispatchCompute(cols, rows, layers);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, active);
    check("hybrid light field");
    prepared = true;
    return true;
}

// Find a conservative footprint on the padded point-light face. The
// perpendicular axes use exactly the order used in shadow.glsl. A box
// crossing the light plane gets a full face. Orthographic maps are rare
// and are kept conservative rather than approximating their rotated box.
Hybrid::Patch Hybrid::coverage(const Hierarchy& live, Row lamp, int face) const {
    if (live.triangles.empty())
        return {};
    if (lamp.w < 0.f)
        return {0, 0, side, side};
    const int k = face / 2, i = (k + 1) % 3, j = (k + 2) % 3;
    V a = live.nodes[0].lo - lamp.xyz, b = live.nodes[0].hi - lamp.xyz;
    const float z0 = (face & 1) ? -b[k] : a[k];
    const float z1 = (face & 1) ? -a[k] : b[k];
    if (z1 < .00009f)
        return {};
    float r = z1 * 1.25001f;
    if (a[i] > r || a[j] > r || b[i] < -r || b[j] < -r)
        return {};
    if (z0 < .0001f)
        return {0, 0, side, side};
    auto pixel = [&](float p) { return int(std::clamp(.5f + .4f * p, 0.f, 1.f) * side); };
    auto lowEdge = [&](int ax) { return std::max(0, pixel(a[ax] / (a[ax] < 0 ? z0 : z1)) - 2); };
    auto highEdge = [&](int ax) { return std::min(side, pixel(b[ax] / (b[ax] > 0 ? z0 : z1)) + 3); };
    int x = lowEdge(i), y = lowEdge(j);
    return {x, y, highEdge(i) - x, highEdge(j) - y};
}

bool Hybrid::movingShadow(const Hierarchy& live) const {
    const auto& tr = live.triangles;
    if (tr.size() != centrePose.size())
        return true;
    if (tr.empty())
        return false;
    // For Film, hold only displacements small compared with the narrowest
    // emitter and the moving set. This is a soft-shadow approximation.
    // Hard and directional lights, cutouts and panes get a fresh test.
    if (cutouts)
        return true;
    const V extent = live.nodes[0].hi - live.nodes[0].lo;
    float threshold = length(extent) * .005f;
    const int lights = int(key.rows[8].xyz.z);
    for (int i = 0; i < lights; ++i) {
        const auto& position = key.rows[16 + i * 4];
        if (key.rows[17 + i * 4].w > 0.f)
            threshold = std::min(threshold, std::max(0.f, position.w) * .0625f);
    }
    const float threshold2 = threshold * threshold;
    for (size_t j = 0; j < tr.size(); ++j) {
        const auto& t = tr[j];
        const auto& c = centrePose[j];
        if (square(t.a - c.a) > threshold2 || square(t.b - c.b) > threshold2 ||
            square(t.c - c.c) > threshold2)
            return true;
    }
    return false;
}

void Hybrid::maps(const Stage& stage, const Hierarchy& live, Result& r) {
    const int count = int(stage.rows[8].xyz.z);
    const int needed = std::max(1, count * 6);
    if (needed > allocated) {
        if (atlas.id) {
            glDeleteTextures(1, &atlas.id);
            atlas.id = 0;
        }
        if (scenery.id) {
            glDeleteTextures(1, &scenery.id);
            scenery.id = 0;
        }
        atlas.make(14, side, side, GL_DEPTH_COMPONENT32F, needed);
        allocated = needed;
        mapsValid = false;
    }
    if (!live.triangles.empty() && !scenery.id && fixedCount)
        scenery.make(15, side, side, GL_DEPTH_COMPONENT32F, allocated);
    Bounds scene = bounds;
    if (!live.triangles.empty()) {
        scene.add(live.nodes[0].lo);
        scene.add(live.nodes[0].hi);
    }
    const Row previous = sun;
    sun = scene.lo.x <= scene.hi.x
              ? Row{(scene.lo + scene.hi) * .5f, std::max(.01f, .51f * length(scene.hi - scene.lo))}
              : Row{{}, 1.f};
    shadow.use();
    glBindVertexArray(vao);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo);
    glDrawBuffer(0);
    glReadBuffer(0);
    glViewport(0, 0, side, side);
    glUniform1i(0, fixedCount);
    glUniform4f(3, sun.xyz.x, sun.xyz.y, sun.xyz.z, sun.w);
    const float clear[4]{};
    for (int i = 0; i < count; ++i) {
        const int row = 16 + i * 4;
        const auto& position = stage.rows[row];
        if (stage.rows[row + 1].w <= 0.f)
            continue;
        const int faces = position.w < 0.f ? 1 : 6;
        if (faces == 1 && square(position.xyz) < 1.e-14f)
            throw std::runtime_error("Shadow map requires a nonzero directional light");
        const bool redraw = !mapsValid || i >= int(mapKey.rows[8].xyz.z) || mapKey.rows[row + 1].w <= 0.f ||
                            std::memcmp(&position, &mapKey.rows[row], sizeof(Row)) != 0 ||
                            (faces == 1 && std::memcmp(&previous, &sun, sizeof(Row)) != 0);
        glUniform1i(1, i);
        for (int face = 0; face < faces; ++face) {
            const int layer = 6 * i + face;
            auto& prev = restore[layer];
            auto next = coverage(live, position, face);
            if (!redraw && !prev.w && !next.w)
                continue;
            glUniform1i(2, face);
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, atlas.id, 0, layer);
            if (!r.mapFaces && glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                throw std::runtime_error("Incomplete shadow map framebuffer");
            auto copy = [&](const Patch& patch, GLuint src, GLuint dst) {
                glCopyImageSubData(src, GL_TEXTURE_2D_ARRAY, 0, patch.x, patch.y, layer, dst,
                                   GL_TEXTURE_2D_ARRAY, 0, patch.x, patch.y, layer, patch.w, patch.h, 1);
            };
            // Restore just the old footprint, then preserve the clean depth
            // under the next pose. No CPU readback or additional sampler taps.
            if (redraw || !fixedCount) {
                glClearBufferfv(GL_DEPTH, 0, clear);
                if (fixedCount)
                    glDrawArrays(GL_TRIANGLES, 0, fixedCount * 3);
                ++r.mapFaces;
            } else if (prev.w)
                copy(prev, scenery.id, atlas.id);
            if (next.w) {
                if (fixedCount)
                    copy(next, atlas.id, scenery.id);
                glDrawArrays(GL_TRIANGLES, fixedCount * 3, int(live.triangles.size()) * 3);
                ++r.mapFaces;
            }
            prev = next;
        }
    }
    mapKey = stage;
    mapsValid = true;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
}

void Hybrid::mark(int index) const {
    glQueryCounter(timestamps[index], GL_TIMESTAMP);
}
double Hybrid::duration(int index) const {
    unsigned long long a = 0, b = 0;
    glGetQueryObjectui64v(timestamps[index], GL_QUERY_RESULT, &a);
    glGetQueryObjectui64v(timestamps[index + 1], GL_QUERY_RESULT, &b);
    return b >= a ? double(b - a) * 1.e-6 : 0.;
}
void Hybrid::develop(Texture& accum) {
    // Reuse the last exposure plane, which has the same size and format.
    if (pupil >= 1.f)
        return;
    lens.use();
    glUniform4f(0, std::sqrt(1.f - pupil * pupil), 0.f, 0.f, 0.f);
    filmSample.image(6);
    dispatch(accum.w, accum.h);
    std::swap(accum.id, filmSample.id);
    accum.unit(6);
    accum.image(0, GL_READ_WRITE);
    check("hybrid aperture");
}

void Hybrid::collect(Result& r) const {
    r.rasterMs = r.surfaceMs = r.directMs = r.diffuseMs = r.reflectionMs = r.resolveMs = r.mapMs = 0.;
    for (int i = 0; i < r.rasterPasses; ++i) {
        const int k = i * 8;
        if (shadow.id)
            r.mapMs += duration(k);
        r.rasterMs += duration(k + 1);
        r.surfaceMs += duration(k + 2);
        r.directMs += duration(k + 3);
        if (diffuse.program.id)
            r.diffuseMs += duration(k + 4);
        if (reflection.program.id)
            r.reflectionMs += duration(k + 5);
        r.resolveMs += duration(k + 6);
    }
}

void Hybrid::draw(const Options& o, const Stage& stage, const Hierarchy& live, int sample, int strip,
                  bool nextPose, Result& r) {
    const int count = o.spp, moving = int(live.triangles.size());
    const int k = sample * 8;
    ++r.rasterPasses;
    mark(k);
    if (!sample) {
        changeWithinExposure = false;
        if (response.id && o.shutter > 1 && !o.restage)
            centrePose = live.triangles;
    } else if (nextPose && !changeWithinExposure)
        changeWithinExposure = !response.id || movingShadow(live);
    if (shadow.id) {
        const int lights = int(stage.rows[8].xyz.z);
        if (!sample || (nextPose && changeWithinExposure) || mapKey.rows[8].xyz.z != stage.rows[8].xyz.z ||
            std::memcmp(&mapKey.rows[16], &stage.rows[16], 4 * lights * sizeof(Row)) != 0)
            maps(stage, live, r);
    }
    mark(k + 1);
    // Each odd sequence starts at the optical centre. Symmetric pairs keep
    // the camera centroid fixed. Absolute sample IDs survive split renders.
    int n = sample + 1 - (count & 1);
    int pair = (n + 1) / 2;
    float sign = (n & 1) ? 1.f : -1.f;
    auto offset = [pair, sign](float step) {
        float t = float(pair) * step;
        return pair ? sign * (t - std::floor(t + .5f)) : 0.f;
    };
    float x = .5f + offset(count == 5 ? .2f : .32249382f);
    float y = .5f + offset(count == 5 ? .4f : .569840291f);
    float radius = pair ? sign * std::sqrt((float(pair) - .5f + .25f * (count & 1)) / float(count / 2)) : 0.f;
    float angle = pi * .618033989f * float(pair);
    float ax = pupil * radius * std::cos(angle), ay = pupil * radius * std::sin(angle);
    // An RGBA32F record holds barycentrics, signed face+1, and axial depth.
    if (fixedCount > 16777216 || moving > 16777216)
        throw std::runtime_error("Hybrid supports up to 2^24 faces per mesh");
    screen.use();
    glViewport(0, 0, visibility.w, visibility.h);
    glBindVertexArray(vao);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    const float clear[4]{};
    glClearBufferfv(GL_COLOR, 0, clear);
    glClearBufferfv(GL_DEPTH, 0, clear);
    glUniform1i(0, fixedCount);
    glUniform4f(1, x, y, ax, ay);
    glUniform4f(2, float(visibility.w), float(visibility.h), .00001f, 0.f);
    glDrawArrays(GL_TRIANGLES, 0, (fixedCount + moving) * 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    mark(k + 2);
    if (response.id) {
        if (!sample)
            centralLight = key;
        primary.image(7, GL_READ_WRITE);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, ticketBinding, tickets.id);
    }
    normals.image(3, GL_READ_WRITE);
    properties.image(5, GL_READ_WRITE);
    filmSample.image(6, GL_READ_WRITE);
    auto run = [&](const Pass& pass, bool indirect = false) {
        pass.program.use();
        glUniform1i(pass.first, sample);
        glUniform1i(pass.count, count);
        glUniform1i(pass.live, moving);
        if (pass.uniformLighting != -1)
            glUniform1i(pass.uniformLighting, (!changeWithinExposure || &pass != &direct) &&
                                                  std::memcmp(&key, &centralLight, sizeof(Stage)) == 0);
        glUniform4f(pass.sensor, x, y, ax, ay);
        glUniform4f(pass.low, low.x, low.y, low.z, 0.f);
        glUniform4f(pass.span, span.x, span.y, span.z, 0.f);
        glUniform4f(pass.sphere, sun.xyz.x, sun.xyz.y, sun.xyz.z, sun.w);
        if (indirect) {
            glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_COMMAND_BARRIER_BIT);
            glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, tickets.id);
            glDispatchComputeIndirect(0);
            glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, 0);
            ++r.launches;
        } else
            for (int row = 0; row < o.height; row += strip) {
                glUniform1i(pass.row, row);
                glDispatchCompute((o.width + 7) / 8, (std::min(strip, o.height - row) + 7) / 8, 1);
                ++r.launches;
                if (strip < o.height && !o.phaseFlush) {
                    glFlush();
                    ++r.flushes;
                }
            }
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    };
    run(surface);
    if (response.id)
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    mark(k + 3);
    run(direct);
    mark(k + 4);
    if (diffuse.program.id)
        run(diffuse);
    mark(k + 5);
    if (response.id) {
        response.image(7, GL_READ_WRITE);
        run(select);
        run(reflection, true);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        if (!sample) {
            // The final material read has retired. Borrow its storage for one
            // separable filter pass and restore the material on the next tap.
            run(smoothX);
            run(smoothY);
        }
    } else if (reflection.program.id)
        run(reflection);
    mark(k + 6);
    run(resolve);
    mark(k + 7);
}
} // namespace forge::gl
