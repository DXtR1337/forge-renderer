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
    freshLobes = slot("freshLobes");
    filmLight = slot("filmLight");
    filmAir = slot("filmAir");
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
    if (o.path == Path::Film) {
        const std::string format =
            std::string("#define GUIDE_FORMAT ") +
            (definitions.find("GUIDE_FILTER") != std::string::npos ? "rgba32f" : "rgba16f") + "\n";
        const bool filed = filmLook(o).cream > 0.f && definitions.find("GUIDE_FILTER") == std::string::npos;
        const std::string split = filed ? "#define DEPTH_LAYERS 1\n" : "";
        velocity.compile(o.shaders, {"velocity.glsl"}, split);
        tiler.compile(o.shaders, {"smear.glsl"}, "#define TILES 1\n" + split);
        smear.compile(o.shaders, {"smear.glsl"}, format + split);
        if (filed) {
            unpark.compile(o.shaders, {"smear.glsl"}, "#define UNPARK 1\n");
            reach.compile(o.shaders, {"reach.glsl"});
            dilate.compile(o.shaders, {"reach.glsl"}, "#define DILATE 1\n");
            sorter.compile(o.shaders, {"reach.glsl"}, "#define SORT 1\n");
            shrink.compile(o.shaders, {"reach.glsl"}, "#define SHRINK 1\n");
            stack.compile(o.shaders, {"layers.glsl"});
        }
    }
    samples = o.spp;
    strict = o.strictReuse;
    look = filmLook(o);
    // Keep the five physical thin-lens samples in the reference variants.
    // The movie path integrates the residual aperture after reflection reuse.
    // That part has to bridge the gap between two samples, which closes with the root
    // of their number. Any narrower and a disc shows the pattern of its samples.
    const float n = float(o.spp);
    pupil = o.path != Path::Film ? 1.f : o.spp <= 9 ? .43f + .032f * n : std::sqrt(1.f - 4.36f / n);
    if (o.path == Path::Film) {
        GLint perStage = 0, slots = 0;
        glGetIntegerv(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS, &perStage);
        glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &slots);
        ticketBinding = o.countRays ? 8 : 7;
        // The streaks read the mesh of the phase before from binding 9.
        if (perStage <= ticketBinding || slots <= 9)
            throw std::runtime_error(
                "Not enough storage bindings for film. Disable counters or use hybrid-b");
        defs += "#define EXPOSURE_CACHE 1\n#define TICKET_SLOT " + std::to_string(ticketBinding) + "\n";
        defs += "#define FILM_LOOK 1\n";
        if (layered())
            defs += "#define DEPTH_LAYERS 1\n";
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
        occlusion.compile(o.shaders, defs, "OCCLUSION");
        air.compile(o.shaders, defs, "AIR");
        airLens.compile(o.shaders, {"air.glsl"}, "#define AIR_LENS 1\n");
    }
}

void Hybrid::bindVolume() const {
    glUniform4f(9, low.x, low.y, low.z, 0.f);
    glUniform4f(10, span.x, span.y, span.z, 0.f);
}

void Hybrid::initialize(const Options& o, const Mesh& fixed, const Hierarchy* tree) {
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
    if (tree && shadow.id && tree->triangles.size() == fixed.faces.size())
        gather(*tree, 2048, fixedClusters);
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
        occlusionMap.make(16, (w + 3) / 4, (h + 3) / 4, GL_RGBA16F);
        airMap.make(17, (w + 3) / 4, (h + 3) / 4, GL_RGBA16F);
        airRaw.make(17, airMap.w, airMap.h, GL_RGBA16F);
        motionMap.make(15, w, h, GL_RGBA16F);
        const int edge = tile = std::max(8, w / 120);
        motionTiles.make(15, (w + edge - 1) / edge, (h + edge - 1) / edge, GL_RGBA16F);
        if (layered()) {
            motionNear.make(23, w, h, GL_RGBA16F);
            nearSum.make(18, w, h, GL_RGBA16F, 0, true);
            farSum.make(19, w, h, GL_RGBA16F, 0, true);
            spread.make(20, w, h, GL_RGBA16F, 0, true);
            topSum.make(24, w, h, GL_RGBA16F, 0, true);
            for (auto& t : reachTiles)
                t.make(21, motionTiles.w, motionTiles.h, GL_RGBA16F);
            cover.make(22, w, h, GL_R8);
            const float clear[4]{};
            glClearTexImage(cover.id, 0, GL_RGBA, GL_FLOAT, clear);
        }
        const float one[4]{1.f, 0.f, 0.f, 0.f}, none[4]{};
        glClearTexImage(occlusionMap.id, 0, GL_RGBA, GL_FLOAT, one);
        glClearTexImage(airMap.id, 0, GL_RGBA, GL_FLOAT, none);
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

// Contiguous ranges of the largest subtrees with at most `target` faces.
// Children keep the partition order of their parent, so a subtree spans
// [leftmost leaf, rightmost leaf]. Escaped leaves keep the original record.
void Hybrid::gather(const Hierarchy& h, int target, std::vector<Cluster>& out) {
    out.clear();
    const auto& n = h.nodes;
    if (h.triangles.empty() || n.empty())
        return;
    if (n.size() == 1 || n[0].count == 0) {
        out.push_back({n[0].lo, 0, n[0].hi, int(h.triangles.size())});
        return;
    }
    auto leaf = [&](int k, int& first, int& count) {
        const u32 a = u32(n[k].offset);
        if (n[k].offset >= 0) {
            first = n[k].offset;
            count = n[k].count;
        } else if ((a >> 30) == 3u) {
            const auto& e = n[a & 0x3fffffffu];
            first = e.offset;
            count = e.count;
        } else {
            first = int(a & 0xffffffu);
            count = int((a >> 24) & 63u);
        }
    };
    auto range = [&](int k, int& first, int& end) {
        int a = k, b = k, c = 0, f = 0;
        while (n[a].count < 0)
            a = n[a].offset;
        while (n[b].count < 0)
            b = n[b].offset + 1;
        leaf(a, first, c);
        leaf(b, f, c);
        end = f + c;
    };
    std::vector<int> stack{0};
    while (!stack.empty()) {
        const int k = stack.back();
        stack.pop_back();
        int first = 0, end = 0;
        range(k, first, end);
        if (n[k].count >= 0 || end - first <= target) {
            if (end > first)
                out.push_back({n[k].lo, first, n[k].hi, end - first});
            continue;
        }
        stack.push_back(n[k].offset + 1);
        stack.push_back(n[k].offset);
    }
}

// Find a conservative footprint on the padded point-light face. The
// perpendicular axes use exactly the order used in shadow.glsl. A box
// crossing the light plane gets a full face. Orthographic maps are rare
// and are kept conservative rather than approximating their rotated box.
Hybrid::Patch Hybrid::project(V lo, V hi, Row lamp, int face) const {
    if (lamp.w < 0.f)
        return {0, 0, side, side};
    const int k = face / 2, i = (k + 1) % 3, j = (k + 2) % 3;
    V a = lo - lamp.xyz, b = hi - lamp.xyz;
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
    Patch p{x, y, highEdge(i) - x, highEdge(j) - y};
    if (p.w <= 0 || p.h <= 0)
        return {};
    return p;
}
Hybrid::Patch Hybrid::coverage(const Hierarchy& live, Row lamp, int face) const {
    if (live.triangles.empty())
        return {};
    return project(live.nodes[0].lo, live.nodes[0].hi, lamp, face);
}
// Queue the clusters inside one face. Returns the union of their footprints.
Hybrid::Patch Hybrid::cull(const std::vector<Cluster>& set, int base, Row lamp, int face) {
    drawFirst.clear();
    drawCount.clear();
    int x0 = side, y0 = side, x1 = 0, y1 = 0;
    for (const auto& c : set) {
        Patch p = project(c.lo, c.hi, lamp, face);
        if (!p.w)
            continue;
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x + p.w);
        y1 = std::max(y1, p.y + p.h);
        const int first = (base + c.first) * 3, count = c.count * 3;
        if (!drawFirst.empty() && drawFirst.back() + drawCount.back() == first)
            drawCount.back() += count;
        else {
            drawFirst.push_back(first);
            drawCount.push_back(count);
        }
    }
    if (drawFirst.empty())
        return {};
    return {x0, y0, x1 - x0, y1 - y0};
}
void Hybrid::submit() {
    if (drawFirst.size() == 1)
        glDrawArrays(GL_TRIANGLES, drawFirst[0], drawCount[0]);
    else if (!drawFirst.empty())
        glMultiDrawArrays(GL_TRIANGLES, drawFirst.data(), drawCount.data(), GLsizei(drawFirst.size()));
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

// Within one exposure a lamp may drift by a small fraction of its own
// radius (a swaying practical, a handheld torch) without a new map: the
// penumbra filter is far wider than the shift. The first phase of every
// frame compares exactly, so split renders still produce the same frames.
bool Hybrid::lampMoved(const Stage& stage, int i, bool exact) const {
    const int row = 16 + 4 * i;
    const Row& a = stage.rows[row];
    const Row& b = mapKey.rows[row];
    if (std::memcmp(&a, &b, sizeof(Row)) == 0)
        return false;
    if (exact || strict || a.w <= 0.f || a.w != b.w)
        return true;
    return square(a.xyz - b.xyz) > (.05f * a.w) * (.05f * a.w);
}
// Same environment and lamps up to flicker of a few percent and the drift
// above. Reused glossy and direct responses then stay within that error.
bool Hybrid::similarLighting(const Stage& a, const Stage& b) const {
    if (std::memcmp(&a, &b, sizeof(Stage)) == 0)
        return true;
    if (strict)
        return false;
    if (std::memcmp(&a, &b, sizeof(Row) * 16) != 0)
        return false;
    const int lights = int(a.rows[8].xyz.z);
    for (int i = 0; i < lights; ++i) {
        const int row = 16 + 4 * i;
        const Row &p = a.rows[row], &q = b.rows[row], &f = a.rows[row + 1], &g = b.rows[row + 1];
        if (p.w != q.w || (p.w <= 0.f ? std::memcmp(&p, &q, sizeof(Row)) != 0
                                      : square(p.xyz - q.xyz) > (.05f * p.w) * (.05f * p.w)))
            return false;
        if (f.xyz.x != g.xyz.x || f.xyz.y != g.xyz.y || f.xyz.z != g.xyz.z || (f.w > 0.f) != (g.w > 0.f) ||
            std::abs(f.w - g.w) > .02f * std::max(std::abs(f.w), std::abs(g.w)))
            return false;
        if (a.rows[row + 2].w != b.rows[row + 2].w || a.rows[row + 3].w != b.rows[row + 3].w)
            return false;
        if (std::memcmp(&a.rows[row + 2], &b.rows[row + 2], 2 * sizeof(Row)) != 0 &&
            (square(a.rows[row + 2].xyz - b.rows[row + 2].xyz) +
             square(a.rows[row + 3].xyz - b.rows[row + 3].xyz)) > (.0025f * p.w * p.w))
            return false;
    }
    return true;
}

void Hybrid::maps(const Stage& stage, const Hierarchy& live, Result& r, bool casters, bool exact) {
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
    const Row previous = sun;
    if (casters || !mapsValid) {
        Bounds scene = bounds;
        if (!live.triangles.empty()) {
            scene.add(live.nodes[0].lo);
            scene.add(live.nodes[0].hi);
        }
        sun = scene.lo.x <= scene.hi.x
                  ? Row{(scene.lo + scene.hi) * .5f, std::max(.01f, .51f * length(scene.hi - scene.lo))}
                  : Row{{}, 1.f};
    }
    bool bound = false, gathered = false;
    const float clear[4]{};
    for (int i = 0; i < count; ++i) {
        const int row = 16 + i * 4;
        const auto& position = stage.rows[row];
        if (stage.rows[row + 1].w <= 0.f) {
            mapKey.rows[row + 1] = stage.rows[row + 1];
            continue;
        }
        const int faces = position.w < 0.f ? 1 : 6;
        if (faces == 1 && square(position.xyz) < 1.e-14f)
            throw std::runtime_error("Shadow map requires a nonzero directional light");
        const bool redraw = !mapsValid || i >= int(mapKey.rows[8].xyz.z) || mapKey.rows[row + 1].w <= 0.f ||
                            lampMoved(stage, i, exact) ||
                            (faces == 1 && std::memcmp(&previous, &sun, sizeof(Row)) != 0);
        if (!redraw && !casters)
            continue;
        if (!bound) {
            shadow.use();
            glBindVertexArray(vao);
            glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo);
            glDrawBuffer(0);
            glReadBuffer(0);
            glViewport(0, 0, side, side);
            glUniform1i(0, fixedCount);
            glUniform4f(3, sun.xyz.x, sun.xyz.y, sun.xyz.z, sun.w);
            bound = true;
        }
        // The lamp drawn in the atlas is the reference for later drift. The
        // shader projects casters from the current lamp, and so does culling.
        const Row lamp = position;
        if (redraw)
            for (int k = 0; k < 4; ++k)
                mapKey.rows[row + k] = stage.rows[row + k];
        if (!gathered) {
            gather(live, 1024, liveClusters);
            gathered = true;
        }
        glUniform1i(1, i);
        for (int face = 0; face < faces; ++face) {
            const int layer = 6 * i + face;
            auto& prev = restore[layer];
            // Queue the casters first: the fixed redraw below reuses the lists.
            Patch next = cull(liveClusters, fixedCount, lamp, face);
            std::vector<GLint> liveFirst;
            std::vector<GLsizei> liveCount;
            if (redraw && fixedCount && !fixedClusters.empty()) {
                liveFirst = drawFirst;
                liveCount = drawCount;
            }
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
                if (fixedCount) {
                    if (fixedClusters.empty())
                        glDrawArrays(GL_TRIANGLES, 0, fixedCount * 3);
                    else {
                        cull(fixedClusters, 0, lamp, face);
                        submit();
                        drawFirst.swap(liveFirst);
                        drawCount.swap(liveCount);
                    }
                }
                ++r.mapFaces;
            } else if (prev.w)
                copy(prev, scenery.id, atlas.id);
            if (next.w) {
                if (fixedCount)
                    copy(next, atlas.id, scenery.id);
                submit();
                ++r.mapFaces;
            }
            prev = next;
        }
    }
    mapKey.rows[8] = stage.rows[8];
    mapsValid = true;
    if (bound) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    }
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
void Hybrid::develop(Texture& accum, Texture& guide, Texture& info, Texture& spare, bool pinhole) {
    if (pinhole) {
        // Nothing covers the set. The next open aperture writes a new map.
        const float none[4]{};
        if (cover.id)
            glClearTexImage(cover.id, 0, GL_RGBA, GL_FLOAT, none);
        return;
    }
    // Reuse the last exposure plane, which has the same size and format.
    const float rest = std::sqrt(std::max(0.f, 1.f - pupil * pupil));
    if (layered()) {
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
        sorter.use();
        cover.image(3, GL_READ_WRITE);
        topSum.image(5, GL_READ_WRITE);
        nearSum.image(6, GL_READ_WRITE);
        spread.image(7, GL_READ_WRITE);
        for (int moving = 0; moving < 2; ++moving) {
            glUniform1i(0, moving);
            dispatch(accum.w, accum.h);
        }
        farSum.unit(19);
        spread.unit(20);
        nearSum.unit(18);
        topSum.unit(24);
        shrink.use();
        for (int level = 1; std::max(accum.w, accum.h) >> level; ++level) {
            glUniform1i(0, level);
            glBindImageTexture(3, nearSum.id, level, 0, 0, GL_WRITE_ONLY, GL_RGBA16F);
            glBindImageTexture(5, topSum.id, level, 0, 0, GL_WRITE_ONLY, GL_RGBA16F);
            glBindImageTexture(6, farSum.id, level, 0, 0, GL_WRITE_ONLY, GL_RGBA16F);
            glBindImageTexture(7, spread.id, level, 0, 0, GL_WRITE_ONLY, GL_RGBA16F);
            dispatch(std::max(1, accum.w >> level), std::max(1, accum.h >> level));
        }
        const float scale = std::max(.05f, rest);
        reach.use();
        glUniform4f(0, scale, float(tile), 0.f, 0.f);
        reachTiles[0].image(7);
        dispatch(reachTiles[0].w, reachTiles[0].h);
        dilate.use();
        glUniform4f(0, scale, float(tile), 0.f, 0.f);
        reachTiles[0].unit(21);
        reachTiles[1].image(7);
        dispatch(reachTiles[1].w, reachTiles[1].h);
        reachTiles[1].unit(21);
        stack.use();
        glUniform4f(0, scale, look.cream, look.cat, look.core);
        glUniform1f(1, float(samples));
        info.image(1, GL_READ_WRITE);
        spare.image(2);
        cover.image(3);
        filmSample.image(6);
        dispatch(accum.w, accum.h);
        cover.unit(22);
        std::swap(guide.id, spare.id);
        guide.unit(8);
        std::swap(accum.id, filmSample.id);
        accum.unit(6);
        accum.image(0, GL_READ_WRITE);
        check("depth layers");
        return;
    }
    if (pupil >= 1.f)
        return;
    lens.use();
    glUniform4f(0, rest, 0.f, 0.f, 0.f);
    filmSample.image(6);
    dispatch(accum.w, accum.h);
    std::swap(accum.id, filmSample.id);
    accum.unit(6);
    accum.image(0, GL_READ_WRITE);
    check("hybrid aperture");
}

void Hybrid::join(Texture& accum, Texture& guide) {
    if (!moved || look.smear <= 0.f)
        return;
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    tiler.use();
    motionMap.unit(13);
    if (layered())
        motionNear.unit(23);
    motionTiles.image(7);
    dispatch(motionTiles.w, motionTiles.h);
    smear.use();
    motionTiles.unit(14);
    guide.image(2, GL_READ_WRITE);
    filmSample.image(6);
    if (layered()) {
        nearSum.unit(18);
        farSum.unit(19);
        spread.unit(20);
        topSum.unit(24);
        normals.image(3);
        properties.image(5);
    }
    dispatch(accum.w, accum.h);
    if (layered()) {
        unpark.use();
        normals.image(3, GL_READ_ONLY);
        properties.image(5, GL_READ_ONLY);
        nearSum.image(7);
        farSum.image(6);
        spread.image(0);
        topSum.image(1);
        dispatch(accum.w, accum.h);
    }
    std::swap(accum.id, filmSample.id);
    accum.unit(6);
    accum.image(0, GL_READ_WRITE);
    visibility.unit(13);
    if (atlas.id)
        atlas.unit(14);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    check("shutter streaks");
}

void Hybrid::march(const Options& o, int frame) {
    if (!air.program.id || look.air <= 0.f)
        return;
    air.program.use();
    glUniform1i(air.first, frame);
    glUniform1i(air.count, o.spp);
    glUniform1i(air.live, lastMoving);
    glUniform1i(air.row, 0);
    glUniform4f(air.sensor, .5f, .5f, 0.f, 0.f);
    glUniform4f(air.low, low.x, low.y, low.z, 0.f);
    glUniform4f(air.span, span.x, span.y, span.z, 0.f);
    glUniform4f(air.sphere, sun.xyz.x, sun.xyz.y, sun.xyz.z, sun.w);
    if (air.filmLight != -1)
        glUniform4f(air.filmLight, look.ao, look.contact, look.skin, look.haze);
    if (air.filmAir != -1)
        glUniform4f(air.filmAir, look.air, std::clamp(look.anisotropy, 0.f, .9f), std::max(1.f, look.reach),
                    0.f);
    airRaw.image(7);
    glDispatchCompute((airMap.w + 7) / 8, (airMap.h + 7) / 8, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    airLens.use();
    airRaw.unit(17);
    airMap.image(7);
    glDispatchCompute((airMap.w + 7) / 8, (airMap.h + 7) / 8, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    airMap.unit(17);
    check("light in the air");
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

void Hybrid::draw(const Options& o, const Stage& stage, const Hierarchy& live, int sample, int phase,
                  int strip, bool opens, const Texture& info, Result& r) {
    // Held geometry still needs its camera streaks, but no new maps or poses.
    const bool nextPose = opens && !o.restage;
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
        // Flicker alone never needs a new map. A moving caster or lamp does.
        const bool casters = !sample || (nextPose && changeWithinExposure);
        const int lights = int(stage.rows[8].xyz.z);
        bool lamps =
            casters || !mapsValid || mapKey.rows[8].xyz.z != stage.rows[8].xyz.z ||
            (strict && std::memcmp(&lastLamps.rows[16], &stage.rows[16], 4 * lights * sizeof(Row)) != 0);
        for (int i = 0; i < lights && !lamps; ++i)
            lamps = (stage.rows[17 + 4 * i].w > 0.f) != (mapKey.rows[17 + 4 * i].w > 0.f) ||
                    (stage.rows[17 + 4 * i].w > 0.f && lampMoved(stage, i, false));
        if (lamps)
            maps(stage, live, r, casters || strict, !sample);
        lastLamps = stage;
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
    // Screen motion between two phases, for the streaks. The first time it runs
    // twice: once for what the central phase still shows, once for the new phase.
    const bool drift = velocity.id && look.smear > 0.f && sample && opens && earlierMesh;
    auto track = [&](bool central) {
        velocity.use();
        glUniform1i(0, phase);
        glUniform1i(1, sameOrder);
        for (int i = 0; i < 4; ++i) {
            const Row& e = earlier.rows[i];
            glUniform4f(2 + i, e.xyz.x, e.xyz.y, e.xyz.z, e.w);
        }
        glUniform1i(6, central);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 9, earlierMesh);
        motionMap.image(7, GL_READ_WRITE);
        if (layered())
            motionNear.image(6, GL_READ_WRITE);
        dispatch(motionMap.w, motionMap.h);
    };
    if (!sample)
        moved = false;
    if (drift && !moved)
        track(true);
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
    if (drift) {
        track(false);
        moved = true;
    }
    earlier = stage;
    mark(k + 2);
    if (response.id) {
        if (!sample) {
            centralLight = key;
            lightingDrift = false;
        } else if (!lightingDrift && !similarLighting(key, centralLight))
            lightingDrift = true;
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
            glUniform1i(pass.uniformLighting, (!changeWithinExposure || &pass != &direct) && !lightingDrift);
        if (pass.freshLobes != -1)
            glUniform1i(pass.freshLobes, !sample || lightingDrift);
        glUniform4f(pass.sensor, x, y, ax, ay);
        glUniform4f(pass.low, low.x, low.y, low.z, 0.f);
        glUniform4f(pass.span, span.x, span.y, span.z, 0.f);
        glUniform4f(pass.sphere, sun.xyz.x, sun.xyz.y, sun.xyz.z, sun.w);
        if (pass.filmLight != -1)
            glUniform4f(pass.filmLight, look.ao, look.contact, look.skin, look.haze);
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
    lastMoving = moving;
    if (occlusion.program.id && look.ao > 0.f) {
        // Quarter-resolution horizon occlusion from this phase's own depth.
        occlusion.program.use();
        glUniform1i(occlusion.first, sample);
        glUniform1i(occlusion.row, 0);
        glUniform4f(occlusion.sensor, x, y, ax, ay);
        occlusionMap.image(7);
        glDispatchCompute(((o.width + 3) / 4 + 7) / 8, ((o.height + 3) / 4 + 7) / 8, 1);
        ++r.launches;
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
        primary.image(7, GL_READ_WRITE);
    }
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
        if (!sample || lightingDrift) {
            // The final material read has retired. Borrow its storage for one
            // separable filter pass and restore the material on the next tap.
            run(smoothX);
            run(smoothY);
        }
    } else if (reflection.program.id)
        run(reflection);
    mark(k + 6);
    if (layered()) {
        nearSum.image(3, GL_READ_WRITE);
        farSum.image(5, GL_READ_WRITE);
        spread.image(7, GL_READ_WRITE);
        topSum.image(1, GL_READ_WRITE);
    }
    run(resolve);
    if (layered())
        info.image(1, GL_READ_WRITE);
    mark(k + 7);
}
} // namespace forge::gl
