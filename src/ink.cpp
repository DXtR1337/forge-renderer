// SPDX-License-Identifier: MIT
#include "ink.hpp"
#include "inkset.hpp"
#include "json.hpp"
#include <utility>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <fstream>
#include <future>
#include <iostream>
#include <thread>
#include <unordered_map>

namespace forge {
using namespace gl;
using std::runtime_error;
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}
float clamp01(float a) {
    return std::min(1.f, std::max(0.f, a));
}
V mix(V a, V b, float t) {
    return a * (1 - t) + b * t;
}
V times(V a, V b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
float luma(V c) {
    return .2126f * c.x + .7152f * c.y + .0722f * c.z;
}
V display(V c) {
    auto f = [](float a) { return std::pow(clamp01(a), 1 / 2.2f); };
    return {f(c.x), f(c.y), f(c.z)};
}

// Mirrors of the records in ink_frame.glsl.
struct Frame {
    Row size, eye, right, up, ahead, key, rim, rimColor, sunX, sunY, mapNear, mapFar, mapSpan, zenith,
        horizon, mist, finish, keyColor, aim;
};
// Mirrors of the records in ink_traits.glsl.
struct Trait {
    std::array<u32, 4> kin{}, map{};
    std::array<float, 4> feel{}, span{}, edge{};
};
struct Lamp {
    Row key, rim, color, bulb;
};
struct Point {
    std::int32_t x, y;
    float q, unused;
};
struct Ink {
    Row light, shade, deep, line, more;
};
static_assert(sizeof(Frame) == 304 && sizeof(Point) == 16 && sizeof(Ink) == 80 && sizeof(Trait) == 80 &&
              sizeof(Lamp) == 64 && sizeof(InkMark) == 16);

struct Extent {
    V low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    void add(V p) {
        low = smaller(low, p);
        high = larger(high, p);
    }
    bool empty() const { return low.x > high.x; }
    V centre() const { return (low + high) * .5f; }
    float radius() const { return .5f * length(high - low); }
};

// The set and the cast in one index space, projected in double precision once per frame. Fixed records
// stay resident, so a still set costs only its projection.
class Drawing {
    struct Eye {
        double p[3], x[3], y[3], z[3], focal, w, h; // twice the pixel straight ahead
    };
    // The guard lies outside the largest map, 32768 samples. Twice the guard in units still fits an int.
    static constexpr double nearest = .05, guard = 40000, unit = 16384;
    std::unordered_map<u32, u32> known;
    size_t fixedVertices = 0, fixedFaces = 0, resident = 0, residentFaces = 0;
    Buffer pastBuffer, pointBuffer, faceBuffer, vertexBuffer, inkBuffer, traitBuffer, markBuffer;
    size_t inksSent = 0;
    std::vector<Trait> traits;
    std::vector<InkMark> marks;

    struct Corner {
        double c[3];
        Vertex v;
        InkMark m;
    };
    static InkMark between(const InkMark& a, const InkMark& b, float t) {
        InkMark m{mix(a.rest, b.rest, t), 0};
        auto part = [t](u32 x, u32 y) { return (float(x) + (float(y) - float(x)) * t) / 65535.f; };
        if (a.over && b.over)
            m.over = inkOver(part(a.over & 65535, b.over & 65535), part(a.over >> 16, b.over >> 16));
        return m;
    }
    static Ink record(const InkStyle& s, bool moving) {
        return {{s.light, s.weight},
                {s.shade, s.edge},
                {s.deep, s.deepEdge},
                {s.line, moving ? 1.f : 0.f},
                {{s.rim, s.flat ? 1.f : 0.f, s.fine}, s.tint}};
    }
    u32 field(World& world, u32 word, bool moving) {
        const u32 id = word & 8191u, key = id | (moving ? 1u << 31 : 0u);
        auto [it, fresh] = known.try_emplace(key, u32(inks.size()));
        if (!fresh)
            return it->second;
        const Material& m = world.materials.at(id);
        // Panes and added light have no paint of their own. The drawing shows what is behind them.
        if (m.kind == 3 || m.kind == 7 || m.kind == 9)
            return it->second = 0;
        if (inks.size() > 32767)
            throw runtime_error("Ink takes at most 32767 combinations of material and mesh");
        InkStyle s = world.inks.empty()
                         ? inkStyle(m, average(world, m.maps[0], false), average(world, m.maps[3], true))
                         : world.inks.at(id);
        for (const auto& [index, change] : world.inkEdits)
            if (index == id)
                change(s);
        inks.push_back(record(s, moving));
        return it->second;
    }
    // Linear mean of a map. A colour counts where it is opaque, light where it shines: a flame is drawn
    // on black, and black is not its colour.
    static V average(const World& world, float map_, bool emission) {
        if (map_ < 0)
            return emission ? V{} : V{1, 1, 1};
        const int key = int(map_ + .5f);
        const auto& map = world.textures.at(size_t(key >> 12)).at(size_t(key & 4095));
        double sum[4]{};
        for (size_t i = 0; i + 3 < map.size(); i += 4 * 7) {
            const double a =
                (emission ? std::max(map[i], std::max(map[i + 1], map[i + 2])) : map[i + 3]) / 255.;
            for (int c = 0; c < 3; ++c)
                sum[c] += a * std::pow(map[i + c] / 255., 2.2);
            sum[3] += a;
        }
        const double n = std::max(sum[3], 1e-9);
        return {float(sum[0] / n), float(sum[1] / n), float(sum[2] / n)};
    }
    void append(World& world, const Mesh& mesh, bool moving) {
        const u32 base = u32(vertices.size());
        vertices.insert(vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        faces.reserve(faces.size() + mesh.faces.size());
        u32 word = 0, paint = 0; // neighbours mostly share their material
        for (const auto& f : mesh.faces) {
            if (&f == mesh.faces.data() || f.m != word)
                paint = field(world, word = f.m, moving);
            faces.push_back({f.a + base, f.b + base, f.c + base, paint});
        }
    }
    // Work on a few parts of a range at once. Every part answers for itself, so their number does not reach
    // the picture. Returns whether all of them said yes.
    template <class F> static bool spread(size_t count, F work) {
        const size_t most = std::clamp<size_t>(std::thread::hardware_concurrency() / 2, 1, 4),
                     parts = count < 32768 ? 1 : most;
        std::vector<std::future<bool>> others;
        for (size_t i = 1; i < parts; ++i)
            others.push_back(
                std::async(std::launch::async, work, count * i / parts, count * (i + 1) / parts));
        bool all = work(0, count / parts);
        for (auto& f : others)
            all &= f.get();
        return all;
    }
    static void toEye(const Eye& e, V p, double* c) {
        const double d[3]{p.x - e.p[0], p.y - e.p[1], p.z - e.p[2]};
        c[0] = d[0] * e.x[0] + d[1] * e.x[1] + d[2] * e.x[2];
        c[1] = d[0] * e.y[0] + d[1] * e.y[1] + d[2] * e.y[2];
        c[2] = d[0] * e.z[0] + d[1] * e.z[1] + d[2] * e.z[2];
    }
    // The nearest whole number, halves away from zero. This is llround without the call.
    static std::int32_t round(double v) {
        const auto n = std::int32_t(v);
        const double rest = v - n;
        return n + (rest >= .5) - (rest <= -.5);
    }
    static bool project(const Eye& e, const double* c, Point& out) {
        out = {0, 0, -1, 0};
        if (c[2] < nearest * .999999) // a point cut at the plane may round to just below it
            return false;
        const double x = e.w + 2 * e.focal * c[0] / c[2], y = e.h - 2 * e.focal * c[1] / c[2];
        if (std::abs(x) > guard + 1 || std::abs(y) > guard + 1)
            return false;
        out = {round(x * unit), round(y * unit), float(1 / c[2]), 0};
        return true;
    }
    // Cut a triangle that reaches behind the camera or far outside the frame.
    void clip(const Eye& e, const Face& f) {
        std::vector<Corner> polygon, next;
        for (u32 i : {f.a, f.b, f.c}) {
            Corner c{{}, vertices[i], marks.empty() ? InkMark{} : marks[i]};
            toEye(e, c.v.p, c.c);
            polygon.push_back(c);
        }
        auto side = [&](const double* c, int plane) {
            if (plane == 0)
                return c[2] - nearest;
            const double s = plane % 2 ? 1 : -1;
            return plane < 3 ? guard * c[2] - s * (e.w * c[2] + 2 * e.focal * c[0])
                             : guard * c[2] - s * (e.h * c[2] - 2 * e.focal * c[1]);
        };
        for (int plane = 0; plane < 5 && polygon.size() >= 3; ++plane) {
            next.clear();
            for (size_t i = 0; i < polygon.size(); ++i) {
                const Corner &a = polygon[i], &b = polygon[(i + 1) % polygon.size()];
                const double p = side(a.c, plane), q = side(b.c, plane);
                if (p >= 0)
                    next.push_back(a);
                if ((p >= 0) != (q >= 0)) {
                    const double t = p / (p - q);
                    Corner c;
                    for (int k = 0; k < 3; ++k)
                        c.c[k] = a.c[k] + (b.c[k] - a.c[k]) * t;
                    c.v.p = mix(a.v.p, b.v.p, float(t));
                    c.v.n = mix(a.v.n, b.v.n, float(t));
                    c.v.u = a.v.u + (b.v.u - a.v.u) * float(t);
                    c.v.v = a.v.v + (b.v.v - a.v.v) * float(t);
                    c.m = between(a.m, b.m, float(t));
                    next.push_back(c);
                }
            }
            polygon.swap(next);
        }
        if (polygon.size() < 3)
            return;
        const u32 base = u32(vertices.size());
        for (const auto& c : polygon) {
            Point p;
            if (!project(e, c.c, p))
                p.q = -1;
            points.push_back(p);
            vertices.push_back(c.v);
            if (!marks.empty())
                marks.push_back(c.m);
        }
        for (u32 i = 2; i < u32(polygon.size()); ++i)
            faces.push_back({base, base + i - 1, base + i, f.m});
    }
    template <class T> static void send(int slot, Buffer& b, const std::vector<T>& data, size_t from) {
        const size_t bytes = data.size() * sizeof(T);
        if (!b.id || bytes > b.capacity) {
            // Leave room, so a scarf that gains a few cut triangles does not reallocate every frame.
            std::vector<T> room(data);
            room.resize(data.size() + data.size() / 4 + 64);
            b.put(slot, room.data(), room.size() * sizeof(T), true);
            return;
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, b.id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, slot, b.id);
        if (data.size() > from)
            glBufferSubData(GL_SHADER_STORAGE_BUFFER, ptrdiff_t(from * sizeof(T)),
                            ptrdiff_t((data.size() - from) * sizeof(T)), data.data() + from);
    }

  public:
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
    std::vector<Point> points;
    std::vector<Ink> inks{Ink{}}; // field 0 is the sky
    size_t casters = 0;
    Extent set, cast, body; // body: the moving mesh without its far ends

    void fix(World& world) {
        append(world, world.fixed, false);
        for (const auto& f : world.fixed.faces)
            if (known[f.m & 8191u])
                for (u32 i : {f.a, f.b, f.c})
                    set.add(world.fixed.vertices[i].p);
        fixedVertices = vertices.size();
        fixedFaces = faces.size();
    }
    // A record names a field for every material, whether this frame shows it or not.
    void paint(const World& world, const Mesh& mesh, const InkPose& ink) {
        if (ink.styles.size() > world.materials.size() || ink.styles.size() > 32766 || ink.lamps.empty() ||
            ink.marks.size() != mesh.vertices.size() || ink.numbers.size() != mesh.vertices.size() ||
            ink.parts.size() != mesh.faces.size())
            throw runtime_error("A recorded drawing does not fit its mesh");
        inks.assign(1, Ink{});
        traits.assign(1, Trait{});
        const int count = int(ink.styles.size()), maps = int(ink.maps.size());
        for (int i = 0; i < count; ++i) {
            InkStyle s = ink.styles[size_t(i)];
            for (const auto& [index, change] : world.inkEdits)
                if (index == u32(i))
                    change(s);
            if (s.lead >= count || s.lamp < 0 || s.lamp >= int(ink.lamps.size()) || s.map >= maps ||
                s.over >= maps || s.first < 0 || s.first >= count || s.pairs >= int(ink.pairs.size()) ||
                s.row < 0 || s.row > 63 || s.body < 0 || s.body > 511 || s.views < 0 || s.views > 8 ||
                (s.views && (s.view < 0 || s.view + s.views > int(ink.views.size()))))
                throw runtime_error("A style of a recorded drawing points past its tables");
            inks.push_back(record(s, true));
            traits.push_back({{u32(s.lead < 0 ? i : s.lead) + 1, u32(s.lamp), u32(s.pairs + 1), u32(s.row)},
                              {u32(s.map + 1), u32(s.over + 1), u32(s.first) + 1,
                               s.views ? u32(s.view) | u32(s.views) << 16 : 0},
                              {s.soft, s.patch, s.gap, s.tone},
                              {s.gapLow, s.gapHigh, float(s.body), s.relief},
                              {s.front, s.head, s.skin ? 1.f : 0.f, float(s.name)}});
        }
        marks = ink.marks;
        vertices = mesh.vertices;
        faces.clear();
        for (size_t i = 0; i < mesh.faces.size(); ++i) {
            const Face& f = mesh.faces[i];
            faces.push_back({f.a, f.b, f.c, ((f.m & 8191u) + 1) | u32(ink.parts[i]) << 16});
        }
        measure(mesh);
    }
    void move(World& world, const Mesh& mesh) {
        vertices.resize(fixedVertices);
        faces.resize(fixedFaces);
        append(world, mesh, true);
        measure(mesh);
    }

  private:
    void measure(const Mesh& mesh) {
        cast = Extent{};
        body = Extent{};
        std::vector<float> axis[3];
        const size_t step = std::max<size_t>(1, mesh.vertices.size() / 4096);
        for (size_t i = 0; i < mesh.vertices.size(); ++i) {
            const V v = mesh.vertices[i].p;
            cast.add(v);
            if (i % step == 0)
                for (int k = 0; k < 3; ++k)
                    axis[k].push_back(v[k]);
        }
        // A kite on a long line should not take the texels of the shadow from the one who holds it.
        if (!axis[0].empty())
            for (int k = 0; k < 3; ++k) {
                std::sort(axis[k].begin(), axis[k].end());
                const size_t n = axis[k].size(), cut = n / 25;
                body.low[k] = axis[k][cut];
                body.high[k] = axis[k][n - 1 - cut];
            }
        casters = faces.size();
        resident = std::min(resident, fixedVertices);
        residentFaces = std::min(residentFaces, fixedFaces);
        bodies = vertices.size();
    }
    size_t bodies = 0;

  public:
    void look(const Stage& s, int w, std::array<float, 2> aim) {
        vertices.resize(bodies);
        faces.resize(casters);
        points.resize(bodies);
        if (!marks.empty())
            marks.resize(bodies);
        Eye e;
        e.w = 2 * aim[0];
        e.h = 2 * aim[1];
        e.focal = s.rows[0].w * w / 36.;
        for (int k = 0; k < 3; ++k) {
            e.p[k] = s.rows[0].xyz[k];
            e.x[k] = s.rows[1].xyz[k];
            e.y[k] = s.rows[2].xyz[k];
            e.z[k] = s.rows[3].xyz[k];
        }
        const bool whole = spread(bodies, [&](size_t from, size_t to) {
            bool all = true;
            for (size_t i = from; i < to; ++i) {
                double c[3];
                toEye(e, vertices[i].p, c);
                all &= project(e, c, points[i]);
            }
            return all;
        });
        if (!whole)
            for (size_t i = 0; i < casters; ++i) {
                const Face f = faces[i];
                const int out = (points[f.a].q < 0) + (points[f.b].q < 0) + (points[f.c].q < 0);
                if (out && f.m)
                    clip(e, f);
            }
    }
    void send() {
        send(0, pointBuffer, points, 0);
        send(1, faceBuffer, faces, residentFaces);
        send(2, vertexBuffer, vertices, resident);
        if (inksSent != inks.size() || !traits.empty())
            inkBuffer.upload(3, inks, true);
        if (!traits.empty()) {
            traitBuffer.upload(7, traits, true);
            markBuffer.upload(5, marks, true);
        }
        inksSent = inks.size();
        resident = bodies;
        residentFaces = casters;
        check("ink geometry");
    }
    void bind() const {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, pointBuffer.id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, faceBuffer.id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, vertexBuffer.id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, inkBuffer.id);
        if (!traits.empty()) {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, markBuffer.id);
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, traitBuffer.id);
        }
    }
    using Earlier =
        std::unordered_map<std::uint64_t, std::vector<Point>>; // vertices of each thing by their numbers
    // Where every vertex stood in the drawing that is remembered, in the order of this one. 0 for a new one.
    void recall(int slot, const InkPose& ink, const Earlier& earlier) {
        std::vector<Point> was(points.size());
        for (const auto& b : ink.blocks) {
            const auto it = earlier.find(b.name);
            if (it == earlier.end())
                continue;
            for (size_t i = b.first; i < b.first + b.count; ++i)
                if (const u32 n = ink.numbers[i]; n < it->second.size())
                    was[i] = it->second[n];
        }
        pastBuffer.upload(slot, was, true);
    }
    void remember(const InkPose& ink, Earlier& earlier) const {
        earlier.clear();
        for (const auto& b : ink.blocks) {
            auto& to = earlier[b.name];
            for (size_t i = b.first; i < b.first + b.count; ++i) {
                const u32 n = ink.numbers[i];
                if (n == ~0u)
                    continue;
                if (n >= to.size())
                    to.resize(size_t(n) + 1);
                to[n] = points[i];
            }
        }
    }
    const Buffer& palette() const { return inkBuffer; }
    std::uint64_t reserved() const {
        return pointBuffer.capacity + faceBuffer.capacity + vertexBuffer.capacity + inkBuffer.capacity;
    }
};

struct Programs {
    Program raster, shadow, surface, across, down, tone, islands, line, glow, finish, video, paint, pen, eye,
        blush, brief;
    void compile(const Options& o, bool painted) {
        auto& d = o.shaders;
        const std::string extra = painted ? "#define PAINTED 1\n" : "";
        raster.compile(d, {"ink_frame.glsl", "ink_raster.glsl"}, "", true);
        shadow.compile(d, {"ink_frame.glsl", "ink_traits.glsl", "ink_shadow.glsl"}, extra, true);
        surface.compile(d, {"ink_frame.glsl", "ink_traits.glsl", "ink_surface.glsl"}, extra);
        across.compile(d, {"ink_frame.glsl", "ink_fields.glsl"}, "#define ACROSS 1\n");
        down.compile(d, {"ink_frame.glsl", "ink_fields.glsl"});
        tone.compile(d, {"ink_frame.glsl", "ink_traits.glsl", "ink_tone.glsl"}, extra);
        islands.compile(
            d, {"ink.glsl", "ink_frame.glsl", "ink_traits.glsl", "ink_forest.glsl", "ink_islands.glsl"},
            extra);
        line.compile(d, {"ink.glsl", "ink_frame.glsl", "ink_traits.glsl", "ink_line.glsl"}, extra);
        if (painted) {
            brief.compile(d, {"ink_frame.glsl", "ink_forest.glsl", "ink_short.glsl"}, extra);
            paint.compile(d, {"ink_frame.glsl", "ink_traits.glsl", "ink_paint.glsl"}, extra);
            pen.compile(d, {"ink_frame.glsl", "ink_mark.glsl"}, "", true);
            eye.compile(d, {"ink_frame.glsl", "ink_mark.glsl"}, "#define EYE 1\n", true);
            blush.compile(d, {"ink_frame.glsl", "ink_mark.glsl"}, "#define EYE 1\n#define BLUSH 1\n", true);
        }
        glow.compile(d, {"ink.glsl", "ink_frame.glsl", "ink_finish.glsl"}, extra + "#define GLOW 1\n");
        finish.compile(d, {"ink.glsl", "ink_frame.glsl", "ink_finish.glsl"},
                       extra + (o.p010 ? "#define OUTPUT_FORMAT rgba16f\n" : ""));
        if (o.nv12 || o.p010)
            video.compile(d, {o.p010 ? "p010.glsl" : "nv12.glsl"});
    }
};
struct Target : Unique {
    GLuint fbo = 0;
    void make(const Texture* color, const Texture* depth) {
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        if (color)
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color->id, 0);
        else {
            glDrawBuffer(0);
            glReadBuffer(0);
        }
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth ? depth->id : 0, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw runtime_error("Ink framebuffer is incomplete");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    ~Target() {
        if (fbo)
            glDeleteFramebuffers(1, &fbo);
    }
};

// The strongest lamp at the subject paints the light. The strongest one behind it draws the rim. A lamp
// inside the subject shines on it from all sides, so it loses weight as it gets closer than `size`.
struct Lights {
    V key{}, tint{1, 1, 1}, rim{}, rimTint{};
};
Lights choose(const Stage& s, V subject, float size) {
    Lights r;
    const V right = s.rows[1].xyz, up = s.rows[2].xyz, ahead = s.rows[3].xyz;
    float best = 0, back = 0;
    const int count = std::clamp(int(s.rows[8].xyz.z), 0, 32);
    for (int i = 0; i < count; ++i) {
        const Row &at = s.rows[size_t(16 + 4 * i)], &flux = s.rows[size_t(17 + 4 * i)];
        V d = at.w < 0 ? at.xyz : at.xyz - subject;
        const float away = square(d), soft = away + size * size,
                    strength =
                        luma(flux.xyz) * flux.w * (at.w < 0 ? 1.f : away / std::max(soft * soft, 1e-12f));
        if (!(strength > 0) || !(square(d) > 1e-12f))
            continue;
        d = unit(d);
        const float power = strength * lampCone(s, i, d);
        if (!(power > 0))
            continue;
        const float peak = std::max(flux.xyz.x, std::max(flux.xyz.y, flux.xyz.z));
        if (power > best) {
            best = power;
            r.key = d;
            r.tint = flux.xyz / peak;
        }
        if (dot(d, ahead) > .15f && power > back) {
            back = power;
            r.rim = d;
            r.rimTint = display(flux.xyz / peak);
        }
    }
    if (!(best > 0)) {
        const V sun = s.rows[11].xyz;
        r.key = square(sun) > 1e-6f ? unit(sun) : unit(up * .75f - right * .5f - ahead * .6f);
    }
    if (!(back > 0) || dot(r.rim, r.key) > .999f) {
        r.rim = unit(ahead * .55f + up * .35f - right * (dot(r.key, right) >= 0 ? .75f : -.75f));
        r.rimTint = mix(display(s.rows[5].xyz), {1, 1, 1}, .45f);
    }
    return r;
}
struct Times : Unique {
    static constexpr int count = 9;
    GLuint q[count]{};
    Times() { glGenQueries(count, q); }
    ~Times() { glDeleteQueries(count, q); }
    void stamp(int n) { glQueryCounter(q[n], GL_TIMESTAMP); }
    double span(int a, int b) {
        unsigned long long x = 0, y = 0;
        glGetQueryObjectui64v(q[a], GL_QUERY_RESULT, &x);
        glGetQueryObjectui64v(q[b], GL_QUERY_RESULT, &y);
        return y >= x ? double(y - x) * 1e-6 : 0;
    }
};
V hexColor(const std::string& s, const std::string& key) {
    if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
        throw runtime_error(key + " must look like #rrggbb");
    const unsigned n = unsigned(std::stoul(s.substr(1), nullptr, 16));
    return {float(n >> 16) / 255, float(n >> 8 & 255) / 255, float(n & 255) / 255};
}
// Apply one entry of a style file.
void restyle(const film::Json& j, InkStyle& s) {
    for (auto [key, color] :
         {std::pair{"light", &s.light}, {"shade", &s.shade}, {"deep", &s.deep}, {"line", &s.line}})
        if (j.has(key))
            *color = hexColor(j.at(key).text(key), key);
    if (j.has("light"))
        s.tint = 0; // a colour somebody chose stays as it is
    if (j.has("edge"))
        s.edge = float(j.at("edge").real("edge", -1, 1));
    if (j.has("deep_edge"))
        s.deepEdge = float(j.at("deep_edge").real("deep_edge", -2, 1));
    if (j.has("weight"))
        s.weight = float(j.at("weight").real("weight", -1, 4));
    if (j.has("rim"))
        s.rim = float(j.at("rim").real("rim", 0, 4));
    if (j.has("fine"))
        s.fine = float(j.at("fine").real("fine", 0, 8));
    if (j.has("flat")) {
        if (j.at("flat").type != film::Json::Bool)
            throw runtime_error("flat must be true or false");
        s.flat = j.at("flat").str == "true";
    }
}
} // namespace

InkStyle inkStyle(const Material& m, V average, V emission) {
    InkStyle s;
    const V paint = times(m.base.xyz, average), glow = m.glow.xyz + emission * std::max(.001f, m.lightScale);
    // What shines more than it reflects looks the same from every side.
    if (m.kind == 1 || m.kind == 5 || m.kind == 8 || luma(glow) > luma(paint)) {
        const float peak = std::max(1.f, std::max(glow.x, std::max(glow.y, glow.z)));
        s.light = s.shade = s.deep = display(glow / peak);
        s.line = s.light * .3f;
        s.weight = .7f;
        s.flat = true;
        return s;
    }
    const V base = display(paint + glow);
    s.light = base;
    s.tint = .45f;
    // Shade is a colour of its own, cooler and not merely darker.
    s.shade = times(base, {.63f, .60f, .75f}) + V{.015f, .012f, .035f};
    s.deep = times(s.shade, {.68f, .66f, .76f});
    s.line = mix(s.deep * .38f, {.055f, .045f, .075f}, .5f);
    return s;
}
void readInkStyles(const std::filesystem::path& path, World& world) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw runtime_error("Cannot open ink styles");
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const film::Json root = film::Json::parse(text);
    root.only("ink styles", {"materials"});
    const film::Json& materials = root.at("materials");
    if (materials.type != film::Json::List)
        throw runtime_error("materials must be a list");
    for (const auto& j : materials.list) {
        j.only("material", {"index", "light", "shade", "deep", "line", "edge", "deep_edge", "weight", "rim",
                            "fine", "flat"});
        const u32 index = u32(j.at("index").integer("index", 0, int(world.materials.size()) - 1));
        const auto change = [j](InkStyle& s) { restyle(j, s); };
        InkStyle trial;
        change(trial); // a wrong value has to fail here, before anything is drawn
        world.inkEdits.emplace_back(index, change);
    }
}
void checkInkShaders(const std::filesystem::path& dir) {
    Options o;
    o.shaders = dir;
    for (int k = 0; k < 2; ++k) {
        o.nv12 = k == 0;
        o.p010 = k == 1;
        Programs p;
        p.compile(o, k == 1);
    }
    PaintedSet set;
    set.compile(dir);
    std::cerr << "Ink shaders linked\n";
}
// Maps, lamps, strokes and the set of a recorded drawing on the card.
namespace {
struct Painter {
    Texture maps, painted, heads, pens, bodies[2], halo, grain;
    Target penTarget, eyeTarget;
    Buffer sheets, views, lamps, pairs, strokes, press;
    std::vector<PicturePtr> loaded;
    PaintedSet set;
    size_t penCount = 0;
    int side = 0, layers = 0;

    void make(int w, int h, const Texture& drawn) {
        painted.make(15, 2 * w, 2 * h, GL_R32UI);
        heads.make(15, 2 * w, 2 * h, GL_R8UI);
        pens.make(15, 2 * w, 2 * h, GL_R8);
        penTarget.make(&pens, nullptr);
        eyeTarget.make(&drawn, nullptr);
        set.make(w, h);
        halo.make(15, (w + 3) / 4, (h + 3) / 4, GL_RGBA16F);
        const auto sheet = paper(w, h);
        grain.make(15, w + 256, h + 256, GL_R16F);
        grain.unit(15);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w + 256, h + 256, GL_RED, GL_FLOAT, sheet.data());
    }
    void load(const InkPose& ink, int w, int h, float unit) {
        int most = 8;
        std::vector<Row> sizes;
        for (const auto& m : ink.maps) {
            if (!m || m->width < 4 || m->height < 4 ||
                m->rgba.size() != size_t(m->width) * size_t(m->height) * 4)
                throw runtime_error("A map of a recorded drawing is broken");
            most = std::max(most, std::max(m->width, m->height));
            sizes.push_back({{float(m->width), float(m->height), 0}, 0});
        }
        const int count = std::max<int>(1, int(ink.maps.size()));
        if (most > side || count > layers) {
            side = most;
            layers = count;
            maps.make(1, side, side, GL_RGBA8UI, layers);
            loaded.clear();
        }
        loaded.resize(size_t(layers));
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        for (size_t i = 0; i < ink.maps.size(); ++i)
            if (loaded[i] != ink.maps[i]) {
                const Picture& m = *ink.maps[i];
                maps.unit(1);
                glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, GLint(i), m.width, m.height, 1, GL_RGBA_INTEGER,
                                GL_UNSIGNED_BYTE, m.rgba.data());
                loaded[i] = ink.maps[i];
            }
        if (sizes.empty())
            sizes.push_back({});
        sheets.upload(6, sizes, true);
        std::vector<Row> cameras;
        for (const auto& v : ink.views) {
            if (v.map < 0 || v.map >= int(ink.maps.size()))
                throw runtime_error("A view of a recorded drawing has no map");
            cameras.insert(cameras.end(), {{v.right, v.at.x},
                                           {v.down, v.at.y},
                                           {v.ahead, v.at.z},
                                           {{v.from, v.range, float(v.map)}, 0}});
        }
        cameras.resize(std::max<size_t>(cameras.size(), 4));
        views.upload(3, cameras, true);
        std::vector<Lamp> all;
        for (const auto& l : ink.lamps)
            all.push_back({{unit_(l.key), l.shadows ? 1.f : 0.f},
                           {unit_(l.rim), l.rimWidth * unit},
                           {l.rimColor, 0},
                           {l.bulb, l.hangs ? 1.f : 0.f}});
        lamps.upload(4, all, true);
        std::vector<float> weights;
        for (const auto& t : ink.pairs) {
            if (t.size() != 4096)
                throw runtime_error("A table of strokes needs 64 by 64 weights");
            weights.insert(weights.end(), t.begin(), t.end());
        }
        weights.resize(std::max<size_t>(weights.size(), 1));
        pairs.upload(5, weights, true);
        std::vector<Row> lines;
        for (const auto& s : ink.pens)
            lines.insert(lines.end(), {{s.a, s.from}, {s.b, s.to}, {{s.cover, s.slack, 0}, 0}});
        penCount = ink.pens.size();
        lines.resize(std::max<size_t>(lines.size(), 3));
        strokes.upload(0, lines, true);
        // One node of the pressure for about 70 pixels at 1080 lines, and a few more to spare.
        const int rows = std::max(3, int(float(h) / (70 * unit)) + 3),
                  columns = std::max(3, int(float(w) / (70 * unit)) + 3);
        std::vector<float> nodes{float(columns), float(rows)};
        const auto numbers = pressure(ink.press, size_t(rows) * size_t(columns));
        nodes.insert(nodes.end(), numbers.begin(), numbers.end());
        press.upload(6, nodes, true);
        check("recorded drawing");
    }
    static V unit_(V v) { return unit(v); }
};
} // namespace
void renderInk(World& world, const Options& o, const Submit& submit) {
    const int w = o.width, h = o.height;
    const bool video = o.nv12 || o.p010;
    const auto& look = o.ink;
    const int hold = std::max(1, int(look.hold));
    if (world.drawn && !world.fixed.faces.empty())
        throw runtime_error("A recorded drawing keeps its whole mesh in the pose");
    if (!world.inks.empty() && world.inks.size() != world.materials.size())
        throw runtime_error("Expected one ink style per material");
    validateMesh(world.fixed, world.materials.size());
    Context context;
    context.initialize();
    GLint viewport[2]{}, vertexBlocks = 0;
    glGetIntegerv(0x0d3a, viewport); // GL_MAX_VIEWPORT_DIMS
    glGetIntegerv(GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS, &vertexBlocks);
    if (2 * w > std::min(context.maxTexture, viewport[0]) ||
        2 * h > std::min(context.maxTexture, viewport[1]))
        throw runtime_error("Ink draws on a doubled map, which exceeds the limits of this driver");
    if (vertexBlocks < 3)
        throw runtime_error("Ink requires three vertex storage blocks");
    Programs p;
    p.compile(o, world.drawn);

    constexpr int mapSide = 2048;
    Texture seen, seenDepth, mapNear, mapFar, fields, tones[3], ids[2], weights[2], steps[2], drawn, glow[2],
        result, movie, faults;
    seen.make(15, 2 * w, 2 * h, GL_RG32F);
    seenDepth.make(15, 2 * w, 2 * h, GL_DEPTH_COMPONENT32F);
    mapNear.make(15, mapSide, mapSide, GL_DEPTH_COMPONENT32F);
    mapFar.make(15, mapSide, mapSide, GL_DEPTH_COMPONENT32F);
    fields.make(15, w, h, GL_RGBA16UI);
    for (auto& t : tones)
        t.make(15, w, h, GL_RG32UI);
    for (int i = 0; i < 2; ++i) {
        ids[i].make(15, w, h, GL_RGBA16UI);
        weights[i].make(15, w, h, GL_RGBA16F);
        steps[i].make(15, w, h, GL_R16F);
        glow[i].make(15, (w + 3) / 4, (h + 3) / 4, GL_RGBA16F);
    }
    drawn.make(15, w, h, GL_RGBA16F);
    result.make(15, w, h, o.p010 ? GL_RGBA16F : GL_RGBA8);
    faults.make(15, 1, 1, GL_R32UI);
    const int wordPixels = o.p010 ? 2 : 4;
    if (video)
        movie.make(15, w / wordPixels, h + h / 2, GL_R32UI);
    Target screen, sunNear, sunFar;
    screen.make(&seen, &seenDepth);
    std::unique_ptr<Painter> painter;
    if (world.drawn) {
        painter = std::make_unique<Painter>();
        painter->set.compile(o.shaders);
        painter->make(w, h, drawn);
        for (auto& t : painter->bodies)
            t.make(15, mapSide, mapSide, GL_R32UI);
    }
    sunNear.make(painter ? &painter->bodies[0] : nullptr, &mapNear);
    sunFar.make(painter ? &painter->bodies[1] : nullptr, &mapFar);
    GLuint vao = 0;
    glGenVertexArrays(1, &vao);
    struct Drop {
        GLuint* id;
        ~Drop() { glDeleteVertexArrays(1, id); }
    } drop{&vao};
    glBindVertexArray(vao);
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glDepthFunc(GL_GREATER);
    glEnable(GL_DEPTH_TEST);
    Buffer frameBuffer, halfFrame, forest[5], state, tally;
    const size_t pixels = size_t(w) * h;
    for (int i = 0; i < 5; ++i)
        forest[i].put(i, nullptr, pixels * 4, true);
    check("ink setup");

    Drawing drawing;
    Times times;
    Result r;
    r.renderer = context.renderer;
    r.driver = context.version;
    r.rows = h;
    r.batch = 1;
    r.rasterOnly = true;
    std::vector<u8> output;
    if (video)
        output.resize(o.videoBytes());
    else
        r.rgba.resize(pixels * 4);
    Stage last{};
    int held = -1;
    bool painted = false, based = false;
    // What the last frame of a steady shot showed: paint, presence of light, of deep shade and of strokes.
    // One for the picture and one for each mirror.
    struct Memory {
        Drawing::Earlier earlier;
        Texture shown[2], was, pressed;
        int frame = -9, last = 0; // which of the two textures holds that frame
    };
    struct Shot { // pieces of several shots may arrive in turns, and each goes on where it stopped
        std::uint64_t name = 0;
        int used = -1;
        std::array<Memory, 4> memories;
    };
    std::vector<std::unique_ptr<Shot>> shots;
    auto remembered = [&](std::uint64_t name, size_t most, int now) -> Shot& {
        auto at = std::find_if(shots.begin(), shots.end(), [&](const auto& q) { return q->name == name; });
        if (at == shots.end()) {
            if (shots.size() < most)
                at = shots.insert(shots.end(), std::make_unique<Shot>());
            else // the one that nobody has seen for the longest time leaves its textures
                at = std::min_element(shots.begin(), shots.end(),
                                      [](const auto& a, const auto& b) { return a->used < b->used; });
            (*at)->name = name;
            for (auto& m : (*at)->memories)
                m.frame = -9;
        }
        (*at)->used = now;
        return **at;
    };
    auto ask = [&](int frame) {
        Pose pose;
        world.animate(pose, double(frame) / o.fps);
        validateMesh(pose.moving, world.drawn && pose.ink ? pose.ink->styles.size() : world.materials.size());
        return pose;
    };
    const auto frameAt = [&](int n) {
        return o.frameIndices.empty() ? o.start + n : o.frameIndices[size_t(n)];
    };
    const auto drawingAt = [&](int frame) {
        return frame >= 0 ? frame / hold : -((-frame + hold - 1) / hold);
    };
    // The cast is drawn on every second frame and held, the camera moves on each. A scene that knows its
    // stage without its mesh is asked for a mesh once per drawing, and for the next one while the card works
    // on this one.
    const bool apart = world.stage && !world.drawn && o.replay;
    struct Cast {
        Mesh mesh;
        double ms = 0;
    };
    const auto cast = [&](int drawing) {
        const auto t = Clock::now();
        Cast c;
        c.mesh = std::move(ask(drawing * hold).moving);
        c.ms = elapsed(t);
        return c;
    };
    std::future<Cast> ahead;
    const float unitLine = float(std::min(w, h)) / 1080.f;
    for (int n = 0; n < o.frames; ++n) {
        const auto t = Clock::now();
        r.index = frameAt(n);
        double waited = 0, animated = 0;
        // A stream only goes forward, so there a drawing starts with the first pose of its group that has
        // arrived.
        Pose whole;
        if (apart)
            world.stage(whole.stage, double(r.index) / o.fps);
        else
            whole = ask(r.index);
        validateStage(whole.stage);
        const InkPose* ink = world.drawn ? whole.ink.get() : nullptr;
        if (world.drawn && !ink)
            throw runtime_error("A recorded drawing is missing in a pose");
        auto& memories =
            remembered(ink ? ink->shot : 0, ink && ink->keep >= size_t(1) << 30 ? 16 : 3, n).memories;
        bool still = false;
        // Figures out of focus and what a mirror shows are drawings of their own and come first, the last one
        // is the picture.
        const size_t layers = ink ? ink->layers.size() : 0;
        bool set = false;
        for (size_t part = 0; part <= layers; ++part) {
            if (part < layers && !ink->layers[part].pose)
                continue;
            const bool mirror = part < layers && ink->layers[part].mirror, cutout = part < layers && !mirror;
            const bool alone =
                cutout || (mirror && ink->layers[part].mirror->dims >= 0); // figures without a set
            const Pose& pose = part < layers ? *ink->layers[part].pose : whole;
            const Stage& s = mirror ? pose.stage : whole.stage;
            validateStage(s);
            Memory& memory = memories[mirror ? std::min(part + 1, memories.size() - 1) : 0];
            const InkPose* const film = ink;
            const InkPose* ink = film ? pose.ink.get() : nullptr;
            auto aim = [&](int w, int h) { return ink ? ink->aim(w, h) : InkPose().aim(w, h); };
            if (cutout || mirror) {
                if (!ink || std::any_of(ink->layers.begin(), ink->layers.end(),
                                        [&](const InkLayer& l) { return cutout || l.pose; }))
                    throw runtime_error("A layer of a recorded drawing is broken");
                validateMesh(pose.moving, ink->styles.size());
            }
            // A record keeps its own time and says itself when the figures change.
            const int drawingIndex = ink ? ink->drawing : drawingAt(r.index);
            // Its patches of tone, brows and strokes follow the camera, so every frame is painted for itself.
            // A held one would carry the camera of whichever frame the clip began with.
            const bool fresh = ink || drawingIndex != held || n == 0;
            if (fresh) {
                if (!std::exchange(based, true)) {
                    drawing.fix(world);
                    if (o.consumeAssets)
                        world.fixed = Mesh{};
                }
                if (ink)
                    drawing.paint(world, pose.moving, *ink);
                else if (apart) {
                    const auto wait = Clock::now();
                    const Cast now = ahead.valid() ? ahead.get() : cast(drawingIndex);
                    waited = elapsed(wait);
                    animated = now.ms;
                    drawing.move(world, now.mesh);
                    for (int next = n + 1; next < o.frames; ++next)
                        if (const int other = drawingAt(frameAt(next)); other != drawingIndex) {
                            ahead = std::async(std::launch::async, cast, other);
                            break;
                        }
                } else if (o.replay && drawingIndex * hold != r.index)
                    drawing.move(world, ask(drawingIndex * hold).moving);
                else
                    drawing.move(world, pose.moving);
                held = drawingIndex;
            }
            // Time and exposure do not reach the drawing. The camera, the lamps, their number and the air do.
            still = painted && !fresh && !std::memcmp(&s, &last, 8 * sizeof(Row)) &&
                    s.rows[8].xyz.z == last.rows[8].xyz.z &&
                    !std::memcmp(&s.rows[11], &last.rows[11], sizeof(Stage) - 11 * sizeof(Row));
            if (!still)
                drawing.look(s, w, aim(w, h));
            // The map stores the number of a triangle as a float.
            if (drawing.faces.size() >= size_t(1) << 24)
                throw runtime_error("Ink takes at most 16777215 triangles in a frame");
            r.cpuMs = elapsed(t) - waited + animated;
            r.prepWaitMs = waited;

            Frame f;
            const V subject = drawing.cast.empty()
                                  ? s.rows[0].xyz + s.rows[3].xyz * std::max(.1f, s.rows[1].w)
                                  : drawing.body.centre();
            Lights lamps = choose(s, subject, drawing.body.empty() ? 0.f : drawing.body.radius());
            if (ink)
                lamps.key = unit(ink->lamps.at(0).key);
            f.size = {{float(w), float(h), .05f}, unitLine};
            f.eye = {s.rows[0].xyz, s.rows[0].w * float(w) / 36.f};
            f.right = {s.rows[1].xyz, .8f * unitLine * look.line};
            // Under 1.25 pixels too few samples share a border and an upright edge starts to tremble again.
            f.up = {s.rows[2].xyz, 1.25f * std::max(1.f, unitLine)};
            f.ahead = {s.rows[3].xyz, float(drawingIndex)};
            f.key = {lamps.key, 7.f * unitLine * look.tone};
            f.rim = {lamps.rim, 3.4f * unitLine * look.rim};
            f.rimColor = {lamps.rimTint, look.shadow > 0 ? 1.f : 0.f};
            // Whole texels: the grid of the shadow map must not slide under a still wall when the cast moves.
            const V side = unit(cross(std::abs(lamps.key.z) < .9f ? V{0, 0, 1} : V{0, 1, 0}, lamps.key));
            const V top = cross(lamps.key, side);
            auto box = [&](const Extent& b, float least) {
                const float radius = std::max(least, b.empty() ? 1.f : b.radius() * 1.04f);
                const float half = std::pow(2.f, std::ceil(std::log2(radius) * 4.f) / 4.f),
                            texel = 2 * half / mapSide;
                const V c = b.empty() ? subject : b.centre();
                auto snap = [&](V axis) { return axis * (std::round(dot(c, axis) / texel) * texel); };
                return Row{snap(side) + snap(top) + lamps.key * dot(c, lamps.key), half};
            };
            Extent all = drawing.set;
            if (!drawing.cast.empty()) {
                all.add(drawing.cast.low);
                all.add(drawing.cast.high);
            }
            // A set that ends at the horizon would leave a few texels for the ground in front of the lens.
            auto around = [&](float radius) {
                const float corner = radius / std::sqrt(3.f);
                return all.empty() || all.radius() <= radius
                           ? all
                           : Extent{subject - V{corner, corner, corner}, subject + V{corner, corner, corner}};
            };
            const float away = length(subject - s.rows[0].xyz);
            // Without a cast the fine map covers what the frame shows at the distance of the subject.
            const float frame = away * 20.f / s.rows[0].w * std::hypot(1.f, float(h) / float(w));
            f.mapNear = box(drawing.cast.empty() ? around(frame) : drawing.body, .05f);
            f.mapFar = box(around(9.f * away), .05f);
            f.sunX = {side, float(mapSide)};
            f.sunY = {top, .02f * look.gap};
            const float middle = dot(all.empty() ? subject : all.centre(), lamps.key),
                        reach = (all.empty() ? 1.f : all.radius()) * 1.05f + .1f;
            f.mapSpan = {{middle - reach, middle + reach, .30f * look.boil}, .016f * look.patch};
            // 0 every frame decides for itself, 1 the first frame of a shot, 2 a drawing that is held, 3 a
            // new one
            const bool steady = ink && ink->steady && !cutout && (!mirror || part + 1 < memories.size());
            const int since = steady && memory.frame >= 0 ? ink->frame - memory.frame : -1;
            f.zenith = {display(s.rows[4].xyz), !steady                              ? 0.f
                                                : since < 0 || since > 1             ? 1.f
                                                : ink->frame / 2 == memory.frame / 2 ? 2.f
                                                                                     : 3.f};
            f.horizon = {display(s.rows[5].xyz), ink ? ink->thin : 0.f};
            f.mist = {display(s.rows[6].xyz), s.rows[4].w * look.mist};
            f.finish = {{.45f * look.bloom, .020f * look.grain, .35f * look.vignette}, float(r.index)};
            f.keyColor = {display(lamps.tint), 0};
            f.aim = {{aim(w, h)[0], aim(w, h)[1], 0}, 0};
            if (ink) {
                f.right.w *= ink->line;
                f.mapSpan.xyz.z = look.boil;
                f.mist.w = 0;
                f.finish.xyz = {ink->bloom * look.bloom,
                                ink->grain * look.grain * std::clamp(unitLine, .5f, 1.f),
                                ink->vignette * look.vignette};
            }
            if (ink && !ink->mirrors.empty()) {
                Frame half = f;
                half.size = {{float((w + 1) / 2), float((h + 1) / 2), f.size.xyz.z}, unitLine / 2};
                half.eye.w /= 2;
                const auto at = aim((w + 1) / 2, (h + 1) / 2);
                half.aim = {{at[0], at[1], 0}, 0};
                halfFrame.put(0, &half, sizeof half, true, GL_UNIFORM_BUFFER);
            }
            frameBuffer.put(0, &f, sizeof f, true, GL_UNIFORM_BUFFER);

            const auto upload = Clock::now();
            if (!still)
                drawing.send();
            if (ink)
                painter->load(*ink, w, h, unitLine);
            r.uploadMs = elapsed(upload);
            r.triangles = drawing.faces.size();
            r.reserved = drawing.reserved();
            times.stamp(0);
            if (!still) {
                drawing.bind();
                const float zero[4]{};
                auto draw = [&](const Target& target, const Program& program, int width, int height,
                                size_t count, bool color) {
                    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
                    glViewport(0, 0, width, height);
                    if (color)
                        glClearBufferfv(GL_COLOR, 0, zero);
                    glClearBufferfv(GL_DEPTH, 0, zero);
                    program.use();
                    if (count)
                        glDrawArrays(GL_TRIANGLES, 0, GLsizei(3 * count));
                };
                draw(screen, p.raster, 2 * w, 2 * h, drawing.faces.size(), true);
                times.stamp(1);
                if (look.shadow > 0) {
                    p.shadow.use();
                    glUniform1i(0, 0);
                    draw(sunNear, p.shadow, mapSide, mapSide, drawing.casters, false);
                    glUniform1i(0, 1);
                    draw(sunFar, p.shadow, mapSide, mapSide, drawing.casters, false);
                }
                glBindFramebuffer(GL_FRAMEBUFFER, 0);
                glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
                if (ink) {
                    if (!alone)
                        painter->set.draw(*ink, s, seen, unitLine, frameBuffer, halfFrame,
                                          std::exchange(set, true));
                    glDisable(GL_DEPTH_TEST);
                    glEnable(GL_BLEND);
                    glBlendEquation(GL_MAX);
                    glBindFramebuffer(GL_FRAMEBUFFER, painter->penTarget.fbo);
                    glViewport(0, 0, 2 * w, 2 * h);
                    glClearBufferfv(GL_COLOR, 0, zero);
                    p.pen.use();
                    seen.unit(0);
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, painter->strokes.id);
                    if (painter->penCount)
                        glDrawArrays(GL_TRIANGLES, 0, GLsizei(6 * painter->penCount));
                    glBlendEquation(GL_FUNC_ADD);
                    glDisable(GL_BLEND);
                    glEnable(GL_DEPTH_TEST);
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
                    drawing.bind();
                    p.paint.use();
                    painter->maps.unit(1);
                    painter->pens.unit(2);
                    painter->painted.image(0);
                    painter->heads.image(1);
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, painter->views.id);
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, painter->sheets.id);
                    dispatch(2 * w, 2 * h);
                    painter->painted.unit(3);
                    painter->bodies[0].unit(4);
                    painter->bodies[1].unit(5);
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, painter->lamps.id);
                }
                times.stamp(2);
                if (steady) {
                    if (!memory.was.id) {
                        for (auto* t : {&memory.shown[0], &memory.shown[1], &memory.was})
                            t->make(15, w, h, GL_R32UI);
                        memory.pressed.make(15, w, h, GL_R8);
                        if (!tally.id)
                            tally.put(8, nullptr, pixels * 12, true);
                    }
                    drawing.recall(8, *ink, memory.earlier);
                    drawing.bind();
                    memory.shown[memory.last].unit(6);
                    memory.was.image(6);
                    const float none = 0;
                    glClearTexImage(memory.pressed.id, 0, GL_RED, GL_FLOAT, &none);
                }
                p.surface.use();
                seen.unit(0);
                mapNear.unit(1);
                mapFar.unit(2);
                fields.image(0);
                tones[0].image(1);
                dispatch(w, h);
                // One dispatch reaches 65535 groups along an axis, so large frames spread over rows of
                // groups.
                auto spread = [](size_t count) {
                    const size_t groups = (count + 63) / 64, wide = std::min<size_t>(groups, 32768);
                    glDispatchCompute(GLuint(wide), GLuint((groups + wide - 1) / wide), 1);
                };
                static const std::array<std::int32_t, 513> none{};
                state.put(5, none.data(), sizeof none, true);
                if (ink && ink->shortest > 0) {
                    p.brief.use();
                    for (int i = 0; i < 3; ++i)
                        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, forest[i].id);
                    fields.image(0, GL_READ_WRITE);
                    if (steady) {
                        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 8, tally.id);
                        memory.was.unit(2);
                        memory.pressed.image(7);
                    }
                    glUniform1f(1, ink->shortest);
                    for (int step = 0; step < 4; ++step) {
                        glUniform1i(0, step);
                        spread(step ? pixels : size_t(h));
                        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT |
                                        GL_TEXTURE_FETCH_BARRIER_BIT);
                    }
                }
                times.stamp(3);

                for (int k = 0; k < 2; ++k) {
                    (k ? p.down : p.across).use();
                    if (k) {
                        ids[0].unit(0);
                        weights[0].unit(1);
                        steps[0].unit(2);
                        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 3, drawing.palette().id);
                    } else {
                        fields.unit(0);
                        if (steady)
                            memory.pressed.unit(1);
                    }
                    ids[k].image(0);
                    weights[k].image(1);
                    steps[k].image(2);
                    dispatch(w, h);
                }
                times.stamp(4);
                auto blur = [&](int a, int b, int c) { // a to c by way of b
                    p.tone.use();
                    glUniform1i(0, 0);
                    tones[a].unit(0);
                    tones[b].image(0);
                    dispatch(w, h);
                    glUniform1i(0, 1);
                    tones[b].unit(0);
                    tones[c].image(0);
                    dispatch(w, h);
                };
                blur(0, 1, 2);
                // tones[2] keeps the smooth light and rim, tones[0] ends up with the two signed sides.
                p.islands.use();
                for (int i = 0; i < 5; ++i)
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, forest[i].id);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, state.id);
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, drawing.palette().id);
                tones[2].unit(0);
                fields.unit(1);
                tones[0].image(0);
                if (steady) {
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 8, tally.id);
                    memory.was.unit(2);
                    memory.pressed.unit(3);
                    memory.shown[1 - memory.last].image(5);
                }
                for (int kind = 0; kind < (ink ? 5 : 3); ++kind) {
                    glUniform1i(1, kind);
                    for (int step = 0; step < 4; ++step) {
                        glUniform1i(0, step);
                        spread(step ? pixels : size_t(h));
                        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
                    }
                }
                glUniform1i(0, 4);
                spread(pixels);
                if (steady) {
                    memory.last = 1 - memory.last;
                    memory.frame = ink->frame;
                    drawing.remember(*ink, memory.earlier);
                }
                glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT |
                                GL_BUFFER_UPDATE_BARRIER_BIT);
                {
                    p.tone.use();
                    glUniform1i(0, 0);
                    tones[0].unit(0);
                    tones[1].image(0);
                    dispatch(w, h);
                    glUniform1i(0, 1);
                    tones[1].unit(0);
                    tones[0].image(0);
                    dispatch(w, h);
                }
                times.stamp(5);
                drawing.bind();
                p.line.use();
                ids[1].unit(0);
                weights[1].unit(1);
                steps[1].unit(2);
                tones[2].unit(3);
                tones[0].unit(4);
                drawn.image(0);
                if (ink) {
                    glUniform1i(0, alone);
                    painter->painted.unit(5);
                    painter->set.behind.unit(6);
                    painter->set.before.unit(7);
                    seen.unit(8);
                    painter->heads.unit(9);
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, painter->lamps.id);
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, painter->pairs.id);
                    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, painter->press.id);
                }
                dispatch(w, h);
                if (ink && !(ink->blushes.empty() && (cutout || ink->eyes.empty()))) {
                    glMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT);
                    glDisable(GL_DEPTH_TEST);
                    glEnable(GL_BLEND);
                    glBindFramebuffer(GL_FRAMEBUFFER, painter->eyeTarget.fbo);
                    glViewport(0, 0, w, h);
                    painter->painted.unit(1);
                    const auto lay = [](const Program& with, const std::vector<InkEye>& all) {
                        with.use();
                        for (const auto& e : all) {
                            glUniform4f(0, e.at.x, e.at.y, e.at.z, e.radius);
                            glUniform4f(1, e.color.x, e.color.y, e.color.z, e.strength);
                            glUniform1f(2, e.open);
                            for (size_t i = 0; i < e.materials.size(); ++i)
                                glUniform1i(3 + int(i), e.materials[i] + 1);
                            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                        }
                    };
                    glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_COLOR);
                    lay(p.blush, ink->blushes);
                    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
                    if (!cutout)
                        lay(p.eye, ink->eyes);
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                    glDisable(GL_BLEND);
                    glEnable(GL_DEPTH_TEST);
                    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
                }
                if (cutout)
                    painter->set.blurred(part, drawn, film->layers[part].blur * unitLine);
                for (size_t i = 0; ink && !cutout && i < ink->layers.size(); ++i)
                    if (const auto& l = ink->layers[i]; l.glass)
                        painter->set.look(drawn, *l.glass, s, aim(w, h), seen, unitLine);
                    else if (l.front && !l.mirror)
                        painter->set.over(drawn, l, i);
                if (mirror)
                    painter->set.keep(part, drawn);
            } else
                for (int i = 1; i < 6; ++i)
                    times.stamp(i);
        }
        times.stamp(6);
        if (look.bloom > 0 && !still) {
            p.glow.use();
            glUniform1f(1, ink ? ink->bloomFrom : .82f);
            const auto run = [&](int step, const Texture& from, const Texture& to) {
                glUniform1i(0, step);
                drawn.unit(0);
                from.unit(1);
                to.image(0);
                dispatch(glow[0].w, glow[0].h);
            };
            run(0, glow[0], glow[0]);
            if (ink) { // a record has two glows, one inside the other
                glUniform1f(2, 4);
                run(1, glow[0], glow[1]);
                run(2, glow[1], painter->halo);
                glUniform1f(2, 14);
            }
            run(1, glow[0], glow[1]);
            run(2, glow[1], glow[0]);
        }
        p.finish.use();
        glClearTexImage(result.id, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        drawn.unit(0);
        glow[0].unit(1);
        if (ink) {
            const auto shift = paperShift(ink->frame);
            painter->halo.unit(2);
            painter->grain.unit(3);
            glUniform2i(0, shift[0], shift[1]);
        }
        result.image(0);
        dispatch(w, h);
        times.stamp(7);
        if (video) {
            glClearTexImage(faults.id, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
            glClearTexImage(movie.id, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
            p.video.use();
            result.image(0, GL_READ_ONLY);
            movie.image(1);
            faults.image(4, GL_READ_WRITE);
            dispatch(w / wordPixels, h / 2);
        }
        times.stamp(8);
        const auto read = Clock::now();
        if (video) {
            movie.read(output.data(), GL_RED_INTEGER, GL_UNSIGNED_INT);
            unsigned bad = 0;
            faults.read(&bad, GL_RED_INTEGER, GL_UNSIGNED_INT);
            if (bad)
                throw runtime_error("Incomplete ink frame " + std::to_string(r.index));
        } else {
            result.read(r.rgba.data());
            for (size_t i = 3; i < r.rgba.size(); i += 4)
                if (r.rgba[i] != 255)
                    throw runtime_error("Incomplete ink frame " + std::to_string(r.index) + " at pixel " +
                                        std::to_string(i / 4));
        }
        if (!still) {
            std::int32_t failed = 0;
            glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, state.id);
            glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof failed, &failed);
            if (failed)
                throw runtime_error("Joining tone patches did not finish");
        }
        check("ink frame");
        r.readMs = elapsed(read);
        r.deliveryBytes = video ? output.size() : r.rgba.size();
        last = whole.stage;
        painted = true;
        if (o.finishPixels)
            o.finishPixels(video ? output : r.rgba);
        r.elapsedMs = elapsed(t);
        r.rasterMs = times.span(0, 1);
        r.mapMs = times.span(1, 2);
        r.surfaceMs = times.span(2, 3);
        r.diffuseMs = times.span(4, 5);
        r.resolveMs = times.span(3, 4) + times.span(5, 6);
        r.gradeMs = times.span(6, 7);
        r.convertMs = times.span(7, 8);
        r.rayMs = times.span(0, 3);
        r.postMs = times.span(3, 8);
        r.reusing = still;
        if (video) {
            const auto handoff = Clock::now();
            o.videoSink(output);
            if (output.size() != o.videoBytes())
                throw runtime_error("Invalid replacement video buffer");
            r.pipeWaitMs = elapsed(handoff);
        }
        submit(r);
    }
}
} // namespace forge
