// SPDX-License-Identifier: MIT
#include "inkset.hpp"
#include <set>

namespace forge {
using namespace gl;
using std::runtime_error;
namespace {
void place(int slot, V v) {
    glUniform3f(slot, v.x, v.y, v.z);
}
void place(int slot, V v, float w) {
    glUniform4f(slot, v.x, v.y, v.z, w);
}
void place(int slot, const std::array<float, 4>& v) {
    glUniform4f(slot, v[0], v[1], v[2], v[3]);
}
} // namespace

void PaintedSet::compile(const std::filesystem::path& d) {
    sky.compile(d, {"ink.glsl", "ink_frame.glsl", "ink_set.glsl"}, "#define SKY 1\n", true);
    card.compile(d, {"ink.glsl", "ink_frame.glsl", "ink_set.glsl"}, "", true);
    halo.compile(d, {"ink.glsl", "ink_frame.glsl", "ink_set.glsl"}, "#define HALO 1\n", true);
    wash.compile(d, {"ink_frame.glsl", "ink_wash.glsl"});
    layer.compile(d, {"ink_layer.glsl"});
    bodies.compile(d);
    reach.compile(d, {"ink_near.glsl"});
    wet.compile(d, {"ink_frame.glsl", "ink_wet.glsl"});
    ring.compile(d, {"ink_frame.glsl", "ink_wet.glsl"}, "#define RINGS 1\n", true);
    glow_.compile(d, {"ink_frame.glsl", "ink_sheen.glsl"}, "#define GLOW 1\n");
    sheen.compile(d, {"ink_frame.glsl", "ink_sheen.glsl"});
    pane.compile(d, {"ink_frame.glsl", "ink_glass.glsl"});
    trail.compile(d, {"ink_glass.glsl"}, "#define MARKS 1\n", true);
    drop.compile(d, {"ink_glass.glsl"}, "#define MARKS 1\n#define DROPS 1\n", true);
}
void PaintedSet::make(int width, int height) {
    w = width;
    h = height;
    bodies.size(0, w, h);
    bodies.size(1, (w + 1) / 2, (h + 1) / 2);
    for (Texture* t : {&behind, &before, &spare})
        t->make(15, w, h, GL_RGBA16F);
    for (Texture* t : {&figures[0], &figures[1]})
        t->make(15, w, h, GL_R32F);
    depth.make(15, w, h, GL_DEPTH_COMPONENT32F);
    glGenFramebuffers(6, targets);
    attach(0, 3);
}
// Half the size, and only for a film with a floor that shines.
void PaintedSet::makeMirror() {
    const int w2 = (w + 1) / 2, h2 = (h + 1) / 2;
    for (Texture* t : {&mirror, &sharp[0], &sharp[1], &soft[0], &soft[1], &streak})
        t->make(15, w2, h2, GL_RGBA16F);
    mirrorDepth.make(15, w2, h2, GL_DEPTH_COMPONENT32F);
    attach(3, 5);
}
void PaintedSet::makeWet() {
    for (Texture* t : {&bright[0], &bright[1]})
        t->make(15, (w + 1) / 2, (h + 1) / 2, GL_R16F);
    pools.make(15, w, h, GL_R16F);
    rings.make(15, w, h, GL_R16F);
    attach(5, 6);
}
void PaintedSet::attach(int first, int last) {
    const std::pair<const Texture*, const Texture*> parts[]{
        {&behind, &depth},       {&before, &depth},  {&behind, nullptr}, // that one may read the depth
        {&mirror, &mirrorDepth}, {&mirror, nullptr}, {&rings, nullptr}};
    for (int i = first; i < last; ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, parts[i].first->id, 0);
        if (parts[i].second)
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, parts[i].second->id,
                                   0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            throw runtime_error("The framebuffer of the painted set is incomplete");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}
PaintedSet::~PaintedSet() {
    if (targets[0])
        glDeleteFramebuffers(6, targets);
    if (marked[0])
        glDeleteFramebuffers(2, marked);
}
const Texture& PaintedSet::texture(const PicturePtr& from, bool passing) {
    const Picture& p = *from;
    auto& hung = pictures[&p];
    auto& t = hung.texture;
    hung.used = drawn;
    hung.passing = passing;
    if (!t) {
        hung.picture = from;
        t = std::make_unique<Texture>();
        t->make(0, p.width, p.height, GL_RGBA8, 0, true);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p.width, p.height, GL_RGBA, GL_UNSIGNED_BYTE, p.rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        check("painted card");
        if (p.passing)
            std::vector<u8>().swap(p.rgba);
    }
    return *t;
}
void PaintedSet::swap() {
    // `behind` stays attached to the framebuffers, so the result goes back into it.
    glCopyImageSubData(spare.id, GL_TEXTURE_2D, 0, 0, 0, 0, behind.id, GL_TEXTURE_2D, 0, 0, 0, 0, w, h, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT |
                    GL_FRAMEBUFFER_BARRIER_BIT);
}
Texture& PaintedSet::kept(size_t number) {
    while (soft_.size() <= number) {
        soft_.push_back(std::make_unique<Texture>());
        soft_.back()->make(15, w, h, GL_RGBA16F);
    }
    return *soft_[number];
}
void PaintedSet::keep(size_t number, const Texture& drawn_) {
    glMemoryBarrier(GL_TEXTURE_UPDATE_BARRIER_BIT);
    glCopyImageSubData(drawn_.id, GL_TEXTURE_2D, 0, 0, 0, 0, kept(number).id, GL_TEXTURE_2D, 0, 0, 0, 0, w, h,
                       1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
}
void PaintedSet::mirrored(const InkReflection& m, size_t number) {
    texture(m.cover, true).unit(2);
    wash.use();
    glUniform1i(0, 9);
    place(1, m.tint, m.share);
    glUniform4f(2, m.box[0], m.box[1], m.box[2], m.box[3]);
    place(3, m.at, m.slack);
    place(4, m.along);
    place(5, m.out, m.dims);
    behind.unit(0);
    depth.unit(1);
    kept(number).unit(3);
    spare.image(0);
    dispatch(w, h);
    swap();
}
void PaintedSet::blurred(size_t number, const Texture& drawn_, float sigma) {
    const Texture& to = kept(number);
    layer.use();
    glUniform1f(1, std::max(.01f, sigma));
    glUniform1i(0, 0);
    drawn_.unit(1);
    spare.image(0);
    dispatch(w, h);
    glUniform1i(0, 1);
    spare.unit(1);
    to.image(0);
    dispatch(w, h);
}
// The tiles of a sheet into its two textures. Those of the last sheet become clear again.
void PaintedSet::lay(const InkSheet& s) {
    constexpr int side = InkSheet::side;
    const bool fresh = sheet[0].w != s.width || sheet[0].h != s.height;
    if (fresh) {
        laid.clear();
        for (Texture& t : sheet)
            t.make(15, s.width, s.height, GL_RGBA8);
        for (int y = 0; y < (s.height + side - 1) / side; ++y)
            for (int x = 0; x < (s.width + side - 1) / side; ++x)
                laid.push_back({std::uint16_t(x), std::uint16_t(y)});
    }
    const std::vector<std::uint8_t> clear[2]{std::vector<std::uint8_t>(side * side * 4, 0),
                                             std::vector<std::uint8_t>(side * side * 4, 255)};
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, side);
    for (int k = 0; k < 2; ++k) {
        sheet[k].unit(15);
        auto put = [&](const std::array<std::uint16_t, 2>& at, const std::uint8_t* from) {
            const int x = at[0] * side, y = at[1] * side;
            if (x < s.width && y < s.height)
                glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, std::min(side, s.width - x),
                                std::min(side, s.height - y), GL_RGBA, GL_UNSIGNED_BYTE, from);
        };
        for (const auto& at : laid)
            put(at, clear[k].data());
        for (size_t i = 0; i < s.at.size(); ++i)
            put(s.at[i], s.rgba.data() + (2 * i + size_t(k)) * side * side * 4);
    }
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    laid = s.at;
    check("sheet over a drawing");
}
void PaintedSet::over(Texture& target, const InkLayer& l, size_t number) {
    if (l.sheet)
        lay(*l.sheet);
    const Texture& top = l.sheet ? sheet[0] : l.pose ? *soft_.at(number) : texture(l.picture, true);
    layer.use();
    glUniform1i(0, l.sheet ? 3 : 2);
    if (l.sheet)
        sheet[1].unit(2);
    target.unit(0);
    top.unit(1);
    spare.image(0);
    dispatch(w, h);
    glCopyImageSubData(spare.id, GL_TEXTURE_2D, 0, 0, 0, 0, target.id, GL_TEXTURE_2D, 0, 0, 0, 0, w, h, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT |
                    GL_FRAMEBUFFER_BARRIER_BIT);
}
void PaintedSet::look(Texture& target, const InkGlass& g, const Stage& stage, std::array<float, 2> aim,
                      const Texture& seen, float unit) {
    auto ready = [] {
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT |
                        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT);
    };
    if (!plate.id) {
        for (Texture& t : small)
            t.make(15, (w + 3) / 4, (h + 3) / 4, GL_RGBA16F);
        plate.make(15, w, h, GL_RGBA16F);
        trailed.make(15, w, h, GL_RG16F);
        dropped.make(15, w, h, GL_RGBA16F);
        const auto numbers = clouds(21, 150);
        patchy.make(15, 512, 512, GL_R32F);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 512, GL_RED, GL_FLOAT, numbers.data());
        glGenFramebuffers(2, marked);
        for (int i = 0; i < 2; ++i) {
            glBindFramebuffer(GL_FRAMEBUFFER, marked[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                   (i ? dropped : trailed).id, 0);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    // Places on the pane become pixels. Whatever lies too close to the lens is left out.
    const V eye = stage.rows[0].xyz;
    const float zoom = stage.rows[0].w / 18 * float(w) / 2;
    auto pixel = [&](double x, double z, double at[2]) {
        const V d = g.at + g.right * float(x) + g.up * float(z) - eye;
        const double away = dot(d, stage.rows[3].xyz), near_ = std::max(away, 1e-3);
        at[0] = aim[0] + dot(d, stage.rows[1].xyz) / near_ * zoom;
        at[1] = aim[1] - dot(d, stage.rows[2].xyz) / near_ * zoom;
        return away;
    };
    std::vector<std::array<float, 4>> lines;
    for (const auto& p : g.panes) {
        std::vector<std::array<float, 2>> corners;
        for (const auto& q : p) {
            double at[2];
            if (pixel(q[0], q[1], at) < .05)
                break;
            corners.push_back({float(at[0]), float(at[1])});
        }
        for (size_t i = 0; corners.size() == p.size() && i < p.size(); ++i) {
            const auto &a = corners[i], &b = corners[(i + 1) % p.size()];
            lines.push_back({a[0], a[1], b[0], b[1]});
        }
    }
    if (lines.empty())
        return;
    struct Mark {
        std::array<float, 4> a, b, c, at;
    };
    std::vector<Mark> list;
    auto shows = [&](const Mark& m) {
        return m.at[2] > 0 && m.at[3] > 0 && m.at[0] < float(w) && m.at[1] < float(h);
    };
    auto stroke = [&](const double* a, const double* b, float radius, float strength, float ends,
                      bool finger) {
        const float more = radius + 1 / ends + 1;
        Mark m{{float(a[0]), float(a[1]), float(b[0]), float(b[1])},
               {radius, strength, ends, finger ? 1.f : 0.f},
               {},
               {}};
        for (size_t i = 0; i < 2; ++i) {
            m.at[i] = std::floor(float(std::min(a[i], b[i])) - more);
            m.at[i + 2] = std::ceil(float(std::max(a[i], b[i])) + more);
        }
        if (shows(m))
            list.push_back(m);
    };
    const float left = g.box[0], top = g.box[3], scale = g.scale;
    for (const auto& t : g.trails) {
        const float age = t[5] / 185, strength = std::min(1.f, (1 - age) * 2.2f);
        double a[2], b[2];
        const double away = pixel(left + t[0] * scale, top - t[1] * scale, a);
        if (strength <= 0 || away < .05 || pixel(left + t[2] * scale, top - t[3] * scale, b) < .05)
            continue;
        stroke(a, b, t[4] * float(zoom * scale / away) * (1 - .45f * age), strength, .8f, false);
    }
    for (const auto& f : g.fingers)
        for (size_t i = 0; i + 1 < f.way.size(); ++i) {
            double a[2], b[2];
            const double away = pixel(f.way[i][0], f.way[i][1], a);
            if (away < .05 || pixel(f.way[i + 1][0], f.way[i + 1][1], b) < .05)
                continue;
            const float wide = f.width * float(zoom / away);
            stroke(a, b, .5f * wide, f.strength, 1 / (3.4f * std::max(.6f, .1f * wide)), true);
        }
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glViewport(0, 0, w, h);
    const float zero[4]{};
    auto draw = [&](int which, const Program& program) {
        glBindFramebuffer(GL_FRAMEBUFFER, marked[which]);
        glClearBufferfv(GL_COLOR, 0, zero);
        if (list.empty())
            return;
        marks.upload(13, list, true);
        program.use();
        glUniform2f(0, float(w), float(h));
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(list.size()));
    };
    ready();
    glBlendEquation(GL_MAX);
    draw(0, trail);
    glBlendEquation(GL_FUNC_ADD);
    list.clear();
    for (const auto& d : g.drops) {
        const double x = left + d[0] * scale, z = top - d[1] * scale, step = .002;
        double c[2], i[2], j[2];
        if (pixel(x, z, c) <= .05)
            continue;
        pixel(x + step, z, i);
        pixel(x, z + step, j);
        const double a = (i[0] - c[0]) / step, b = (j[0] - c[0]) / step, e = (i[1] - c[1]) / step,
                     f = (j[1] - c[1]) / step, all = a * f - b * e;
        const float r = d[2] * scale, wide = r * float(std::sqrt(std::fabs(all)));
        if (std::fabs(all) <= 1 || wide < .45f)
            continue;
        const float longer = 1 + std::min(1.1f, d[3] * 3.2f) + (r > .0045f ? .22f : 0.f),
                    up = std::floor(wide * 1.45f * (1 + longer)) + 2, side = std::floor(wide * 1.6f) + 2;
        const float cx = std::trunc(float(c[0])), cy = std::trunc(float(c[1]));
        Mark m{{float(c[0]), float(c[1]), r, wide},
               {float(f / all), float(-b / all), float(-e / all), float(a / all)},
               {.13f * std::sin(d[4] * 40), d[4] * 6.28f, d[4] * 17, longer},
               {cx - side, cy - up, cx + side + 1, cy + side + 1}};
        if (shows(m))
            list.push_back(m);
    }
    draw(1, drop);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ready();

    pane.use();
    glUniform1i(0, 0);
    target.unit(0);
    small[0].image(0);
    dispatch(small[0].w, small[0].h);
    ready();
    layer.use();
    glUniform1f(1, 3.4f * unit);
    for (int way = 0; way < 2; ++way) {
        glUniform1i(0, way);
        small[way].unit(1);
        small[1 - way].image(0);
        dispatch(small[0].w, small[0].h);
        ready();
    }
    edges.upload(14, lines, true);
    breaths.upload(15, g.breaths.empty() ? std::vector<std::array<float, 4>>(1) : g.breaths, true);
    if (g.scratch) // a new picture takes the first unit for a moment
        texture(g.scratch, true).unit(6);
    pane.use();
    glUniform1i(0, 1);
    place(1, g.at, float(lines.size()));
    place(2, g.right, float(g.breaths.size()));
    place(3, g.up, g.strength);
    place(4, g.box);
    glUniform4f(5, g.mist, g.streak, g.shift + dot(eye - g.at, g.right) * .42f, g.bright);
    place(6, g.tone, 0);
    place(7, g.mistColor, 0);
    place(8, g.warm, 0);
    place(9, g.cold, 0);
    target.unit(0);
    small[0].unit(1);
    depth.unit(2);
    seen.unit(3);
    trailed.unit(4);
    patchy.unit(5);
    glUniform4f(10, g.scratchBox[0], g.scratchBox[1], g.scratch ? g.scratchBox[2] : 0, g.scratchBox[3]);
    glUniform1f(11, g.scratchLight);
    plate.image(0);
    dispatch(w, h);
    ready();
    glUniform1i(0, 2);
    plate.unit(1);
    dropped.unit(6);
    spare.image(0);
    dispatch(w, h);
    glCopyImageSubData(spare.id, GL_TEXTURE_2D, 0, 0, 0, 0, target.id, GL_TEXTURE_2D, 0, 0, 0, 0, w, h, 1);
    ready();
    check("glass over a drawing");
}
void PaintedSet::blur(float sigma) {
    if (sigma < .3f)
        return;
    wash.use();
    for (int way = 0; way < 2; ++way) {
        glUniform1i(0, way);
        glUniform4f(2, sigma, 0, 0, 0);
        behind.unit(0);
        spare.image(0);
        dispatch(w, h);
        swap();
    }
}
// What a lamp sees, for the wash program that is in use.
void PaintedSet::throwOn(const std::shared_ptr<const InkCast>& c) {
    if (thrown != c) {
        auto fill = [&](Texture& t, GLenum format, GLenum rows, GLenum type, const void* data) {
            if (t.w != c->width || t.h != c->height || t.format != format)
                t.make(15, c->width, c->height, format);
            t.unit(15);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c->width, c->height, rows, type, data);
        };
        fill(cast[0], GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, c->cover.data());
        if (!c->away.empty())
            fill(cast[1], GL_R16, GL_RED, GL_UNSIGNED_SHORT, c->away.data());
        thrown = c;
    }
    place(5, c->eye, c->scale);
    place(6, c->right, c->middle[0]);
    place(7, c->up, c->middle[1]);
    place(8, c->ahead, c->reach);
    glUniform4f(9, c->corner[0], c->corner[1], c->whole[0], c->whole[1]);
    glUniform4f(10, c->grows, c->nearest, c->fades, c->level);
}
// One card into the bound target. Layers as `mode` in ink_set.glsl.
void PaintedSet::hang(const InkCard& c, const InkPose& pose, int layer) {
    texture(c.picture).unit(0);
    place(0, c.at);
    place(1, c.right);
    place(2, c.up);
    place(3, c.box);
    place(4, c.extent);
    place(10, c.part);
    place(5, c.tint, c.cover);
    glUniform1f(6, c.slack);
    glUniform1i(7, layer);
    place(8, pose.mist, c.late ? 0.f : pose.mistDensity); // the air is painted before the cards on top
    glUniform1f(9, pose.mistFrom);
    glDepthMask(0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDepthMask(1);
    if (!c.solid)
        return;
    glUniform1i(7, layer | 2);
    glColorMask(0, 0, 0, 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glColorMask(1, 1, 1, 1);
}
void PaintedSet::glow(const InkHalo& l) {
    place(0, l.at, l.radius);
    place(1, l.color, l.open < 0 ? l.strength : -l.strength * l.open);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}
// Reflections of the set in a wet floor. Figures have none.
void PaintedSet::soak(const InkPose& pose, const Stage& stage, float unit) {
    if (!mirror.id)
        makeMirror();
    if (!pools.id)
        makeWet();
    const InkWet& q = pose.wet;
    const V eye = stage.rows[0].xyz;
    const float zero[4]{}, sky_[4]{q.sky.x, q.sky.y, q.sky.z, 1};
    const int w2 = mirror.w, h2 = mirror.h;
    if (!noise.id) {
        const auto numbers = clouds(77, 120, 1.8);
        noise.make(15, 512, 512, GL_R32F);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 512, GL_RED, GL_FLOAT, numbers.data());
    }
    auto ready = [] {
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT |
                        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    };
    glBindFramebuffer(GL_FRAMEBUFFER, targets[3]);
    glViewport(0, 0, w2, h2);
    glClearBufferfv(GL_COLOR, 0, sky_);
    glClearBufferfv(GL_DEPTH, 0, zero);
    glEnable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GEQUAL);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    card.use();
    for (const auto& c : q.cards)
        hang(c, pose, 12);
    glDisable(GL_DEPTH_TEST);
    ready();
    glBindFramebuffer(GL_FRAMEBUFFER, targets[4]);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
    halo.use();
    mirrorDepth.unit(0);
    for (const auto& l : q.halos)
        glow(l);
    if (!q.drops.empty()) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[5]);
        glViewport(0, 0, w, h);
        glClearBufferfv(GL_COLOR, 0, zero);
        glBlendEquation(GL_MAX);
        ring.use();
        for (const auto& d : q.drops)
            if (dot(d.at - eye, stage.rows[3].xyz) > .4f) {
                place(0, d.at, d.age);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            }
        glBlendEquation(GL_FUNC_ADD);
    }
    glDisable(GL_BLEND);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ready();
    wet.use();
    auto step = [&](int n, int width, int height) {
        glUniform1i(0, n);
        dispatch(width, height);
        ready();
    };
    const float u = unit / 2;
    glUniform4f(1, std::max(.6f, 1.2f * u), std::max(.8f, 2.2f * u), float(int(95 * u)),
                float(std::max(3, (2 * int(95 * u) + 1) / 4) / 2));
    glUniform4f(2, q.floors[0], q.floors[std::min(size_t(1), q.floors.size() - 1)],
                q.floors[std::min(size_t(2), q.floors.size() - 1)],
                q.floors[std::min(size_t(3), q.floors.size() - 1)]);
    glUniform4f(3, float(std::min(size_t(4), q.floors.size())), q.below, q.strength,
                q.drops.empty() ? 0.f : 1.f);
    place(4, q.puddle);
    place(5, q.edge);
    mirror.unit(0);
    sharp[0].image(0);
    soft[0].image(1);
    step(0, w2, h2);
    sharp[0].unit(0);
    soft[0].unit(1);
    sharp[1].image(0);
    soft[1].image(1);
    step(1, w2, h2);
    mirror.unit(0);
    soft[1].unit(1);
    streak.image(0);
    step(2, w2, h2);
    glUniform4f(1, std::max(1.f, std::round(31 * unit / 4)), 0, 0, 0);
    behind.unit(0);
    bright[0].image(0);
    step(3, w2, h2);
    bright[0].unit(0);
    bright[1].image(0);
    step(4, w2, h2);
    depth.unit(2);
    noise.unit(3);
    pools.image(0);
    step(5, w, h);
    behind.unit(0);
    sharp[1].unit(1);
    rings.unit(3);
    streak.unit(4);
    pools.unit(5);
    bright[1].unit(6);
    spare.image(0);
    step(6, w, h);
    swap();
}
// Three rings of light around everything that shines by itself, from narrow to wide.
void PaintedSet::radiate(Texture& picture, Texture& spare_, int perTexel, float amount, float unit) {
    if (!shine[0].id)
        for (Texture& t : shine)
            t.make(15, (w + 3) / 4, (h + 3) / 4, GL_RGBA16F);
    auto ready = [] { glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT); };
    auto step = [&](int n, const Texture& from, const Texture& to, float sigma, float share, bool first) {
        glUniform1i(0, n);
        glUniform4f(1, sigma, 0, 0, 0);
        glUniform4f(2, share, first ? 1.f : 0.f, 0, 0);
        from.unit(0);
        to.image(0);
        dispatch(to.w, to.h);
        ready();
    };
    glow_.use();
    ready();
    step(0, bodies.samples(), shine[0], float(perTexel), 0, false);
    shine[2].image(2, GL_READ_WRITE);
    int ring_ = 0;
    for (const auto& [radius, share] : {std::pair{5.f, .75f}, {20.f, .75f}, {70.f, .95f}}) {
        step(1, shine[0], shine[1], std::max(.6f, radius * unit / 4), 0, false);
        // Its columns go on top of the rings before, into the picture that is bound at 2.
        glUniform1i(0, 2);
        glUniform4f(2, share, ring_++ ? 0.f : 1.f, 0, 0);
        shine[1].unit(0);
        shine[2].image(0);
        dispatch(shine[2].w, shine[2].h);
        ready();
    }
    shine[2].unit(1);
    step(3, picture, spare_, 0, amount, false);
    glCopyImageSubData(spare_.id, GL_TEXTURE_2D, 0, 0, 0, 0, picture.id, GL_TEXTURE_2D, 0, 0, 0, 0, picture.w,
                       picture.h, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT |
                    GL_FRAMEBUFFER_BARRIER_BIT);
}
// Floors that show the lit set: it is drawn once more upside down, in half the size, and pulled into streaks.
void PaintedSet::reflect(const InkPose& pose, const Stage& stage, float unit, const Buffer& frame,
                         const Buffer& half) {
    if (!mirror.id)
        makeMirror();
    auto ready = [] {
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT |
                        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    };
    const float zero[4]{};
    for (const auto& q : pose.mirrors) {
        if (stage.rows[0].xyz.z <= q.level)
            continue;
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, half.id);
        glBindFramebuffer(GL_FRAMEBUFFER, targets[3]);
        glViewport(0, 0, mirror.w, mirror.h);
        const float empty[4]{q.empty.x, q.empty.y, q.empty.z, 1};
        glClearBufferfv(GL_COLOR, 0, empty);
        glClearBufferfv(GL_DEPTH, 0, zero);
        glEnable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_GEQUAL);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        card.use();
        for (const auto& c : q.cards)
            hang(c, pose, 12);
        glDisable(GL_DEPTH_TEST);
        ready();
        // On lacquer the glow of a lamp is paint like the rest: the light falls on it, and an empty sky has
        // none.
        const bool lacquer = !q.sheens.empty() && q.sheens[0].varnish;
        auto shine = [&] {
            glBindFramebuffer(GL_FRAMEBUFFER, targets[4]);
            glViewport(0, 0, mirror.w, mirror.h);
            glEnable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
            halo.use();
            glUniform1f(2, lacquer ? 1.f : 0.f);
            mirrorDepth.unit(0);
            for (const auto& l : q.halos)
                glow(l);
            glUniform1f(2, 0);
            ready();
        };
        if (lacquer)
            shine();
        InkBodies below;
        for (const auto& b : pose.bodies)
            if (q.bodies && b.ghost <= 0) {
                below = b;
                for (auto& i : below.list)
                    i.rows[2] = {i.rows[2].xyz * -1.f, 2 * q.level - i.rows[2].w};
            }
        const InkBodies* own = below.list.empty() ? nullptr : &below;
        bodies.begin(1, q.room, own);
        if (own)
            bodies.trace(*own, stage, pose.shift, mirrorDepth);
        bodies.draw(q.room, own, targets[3], mirror, mirrorDepth, streak, &q.level);
        if (own && q.glow > 0)
            radiate(mirror, streak, 4, q.glow, unit);
        if (!lacquer)
            shine();
        glDisable(GL_BLEND);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, frame.id);
        ready();
        const float u = unit / 2;
        for (const auto& s : q.sheens) {
            sheen.use();
            const int tall = std::max(3, int(s.streak * u) | 1),
                      wide = std::max(1, int((s.varnish ? 5 : .12f * s.streak) * u) | 1);
            glUniform4f(1, std::max(s.varnish ? .7f : .6f, (s.varnish ? 2.2f : .045f * s.streak) * u),
                        float(wide / 2), float(tall / 2), float(std::max(3, tall / 4 | 1) / 2));
            glUniform4f(2, s.strength, s.varnish ? .65f : .6f, s.varnish ? .35f : .4f, s.varnish ? 1.f : 0.f);
            place(3, s.box);
            glUniform4f(4, q.level, s.where ? s.where->x : 0, s.where ? s.where->y : 0,
                        s.where ? 1 / s.where->cell : 0);
            auto step = [&](int n, const Texture& from, const Texture& to) {
                glUniform1i(0, n);
                from.unit(0);
                to.image(0);
                dispatch(to.w, to.h);
                ready();
            };
            soft[0].image(1);
            step(0, mirror, sharp[0]);
            step(1, sharp[0], sharp[1]);
            soft[0].unit(1);
            step(2, sharp[1], streak);
            streak.unit(1);
            depth.unit(2);
            if (s.where) {
                auto& kept = grounds[s.where.get()];
                if (!kept.texture) {
                    kept.shape = s.where;
                    kept.texture = std::make_unique<Texture>();
                    kept.texture->make(3, s.where->width, s.where->height, GL_R8);
                    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s.where->width, s.where->height, GL_RED,
                                    GL_UNSIGNED_BYTE, s.where->cover.data());
                    check("map of a floor");
                }
                kept.texture->unit(3);
            }
            step(3, behind, spare);
            swap();
        }
    }
    check("reflections of a set");
}
void PaintedSet::change(const InkPose& pose, const Stage& stage, float unit, bool early) {
    const V eye = stage.rows[0].xyz, ahead = stage.rows[3].xyz;
    for (const auto& c : pose.washes) {
        if (c.early != early)
            continue;
        if (c.kind == InkWash::Dim)
            blur(c.blur * unit);
        InkWash at = c;
        if (c.kind == InkWash::Spot) {
            const V d = c.beyond - eye;
            const float z = dot(d, ahead), focal = stage.rows[0].w * float(w) / 36.f;
            if (z < .05f)
                continue;
            const auto middle = pose.aim(w, h);
            at.x = middle[0] + dot(d, stage.rows[1].xyz) / z * focal;
            at.y = middle[1] - dot(d, stage.rows[2].xyz) / z * focal;
            at.blur = c.blur * focal / z;
        }
        if (c.kind == InkWash::Beam) {
            const V a = c.beyond - eye, b = c.end - eye;
            if (std::min(dot(a, ahead), dot(b, ahead)) < .4f)
                continue;
        }
        wash.use();
        if (c.kind == InkWash::Cast) {
            throwOn(c.cast);
            cast[0].unit(2);
            cast[1].unit(3);
        }
        glUniform1i(0, c.kind == InkWash::Dim    ? 2
                       : c.kind == InkWash::Calm ? 3
                       : c.kind == InkWash::Spot ? 4
                       : c.kind == InkWash::Beam ? 5
                       : c.kind == InkWash::Lamp ? 8
                       : c.kind == InkWash::Band ? 10
                       : c.kind == InkWash::Pool ? 11
                       : c.cast->away.empty()    ? 7
                                                 : 6);
        if (c.kind == InkWash::Band) {
            place(5, {c.box[0], c.box[2], c.box[4]}, 0);
            place(6, {c.box[1], c.box[3], c.box[5]}, 0);
        }
        if (c.kind == InkWash::Pool) {
            place(5, {c.box[0], c.box[1], c.box[2]}, c.box[3]);
            place(6, {c.box[4], c.box[5], 0}, 0);
        }
        place(4, c.end);
        place(1, c.color, c.amount);
        glUniform4f(2, at.x, at.y, at.blur, 0);
        place(3, c.beyond, c.from);
        behind.unit(0);
        depth.unit(1);
        spare.image(0);
        dispatch(w, h);
        swap();
    }
}
void PaintedSet::draw(const InkPose& pose, const Stage& stage, const Texture& seen, float unit,
                      const Buffer& frame, const Buffer& half, bool again) {
    const V eye = stage.rows[0].xyz, ahead = stage.rows[3].xyz;
    // The set of the last frames stays, because a film may go back and forth between a few places. Beyond
    // a limit whatever was not seen for the longest time leaves.
    if (!again)
        ++drawn;
    size_t all = 0;
    std::vector<const std::vector<InkCard>*> lists{&pose.cards, &pose.wet.cards};
    for (const auto& m : pose.mirrors)
        lists.push_back(&m.cards);
    for (const auto* list : lists)
        for (const auto& c : *list) {
            const auto known = pictures.find(c.picture.get());
            if (known == pictures.end())
                all += c.picture->bytes();
            else
                known->second.used = drawn;
        }
    for (auto i = pictures.begin(); i != pictures.end();)
        if (i->second.passing && i->second.used + 1 < drawn)
            i = pictures.erase(i);
        else
            all += (i++)->first->bytes();
    std::set<const Picture*> held;
    while (all > pose.keep) {
        auto oldest = pictures.end();
        for (auto i = pictures.begin(); i != pictures.end(); ++i)
            if (i->second.used != drawn && !held.count(i->first) &&
                (oldest == pictures.end() || i->second.used < oldest->second.used))
                oldest = i;
        if (oldest == pictures.end())
            break;
        // Another thread may be preparing a frame with this picture. Then it has to stay.
        const std::weak_ptr<const Picture> known = oldest->second.picture;
        const size_t bytes = oldest->first->bytes();
        const bool passes = oldest->first->passing;
        oldest->second.picture.reset();
        if (auto again = known.lock(); again && passes) {
            oldest->second.picture = again;
            held.insert(again.get());
            continue;
        }
        all -= bytes;
        pictures.erase(oldest);
    }

    reach.use();
    glUniform1i(1, int(std::ceil(2 * unit)));
    for (int i = 0; i < 3; ++i) {
        glUniform1i(0, i);
        (i ? figures[(i - 1) & 1] : seen).unit(0);
        figures[i & 1].image(0);
        dispatch(w, h);
    }

    glViewport(0, 0, w, h);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, targets[2]);
    sky.use();
    place(0, pose.zenith, pose.clouds);
    place(1, pose.middle, pose.time);
    place(2, pose.horizon);
    const V moon = pose.moon - eye;
    const float away = length(moon);
    if (pose.moonRadius > 0 && away > 1e-3f)
        place(3, moon / away, pose.moonRadius / away);
    else
        place(3, {}, 0);
    glUniform1f(4, pose.moonPhase);
    glUniform1i(5, pose.sky ? 1 : 0);
    if (pose.sky)
        texture(pose.sky, true).unit(0);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    const float zero[4]{};
    for (int i = 0; i < 2; ++i) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[i]);
        if (i)
            glClearBufferfv(GL_COLOR, 0, zero);
        glClearBufferfv(GL_DEPTH, 0, zero);
    }
    glDepthFunc(GL_GEQUAL);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    // Lamps, beams and ghosts change the finished set, also where it stands before the figures. So the set is
    // painted as a whole, and in the end the part before them is cut out of it. Glass and signs that hide
    // nothing are seen there only on something solid.
    const bool room = pose.room.lit || !pose.bodies.empty();
    // The film measures how deep a card reaches: the farthest of its corners and middles, along the view.
    auto isFar = [&](const InkCard& c) {
        float most = -1e9f;
        for (int i = 0; i < 9; ++i) {
            const float x = c.box[0] + (c.box[1] - c.box[0]) * float(i % 3) / 2,
                        y = c.box[2] + (c.box[3] - c.box[2]) * float(i / 3) / 2;
            most = std::max(most, dot(c.at + c.right * x + c.up * y - eye, ahead));
        }
        return pose.farBlur > 0 && most > pose.farFrom;
    };
    auto cards = [&](int layer, bool distant, bool every, bool late = false) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[layer]);
        glEnable(GL_DEPTH_TEST);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        card.use();
        figures[0].unit(1);
        for (const auto& c : pose.cards) {
            if (!every && (c.late != late || (!late && isFar(c) != distant)))
                continue;
            hang(c, pose, layer ? 17 : 4);
        }
        glDisable(GL_DEPTH_TEST);
    };
    auto halos = [&](bool distant, bool late = false) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[2]);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
        halo.use();
        depth.unit(0);
        for (const auto& l : pose.halos) {
            const bool isFar = pose.farBlur > 0 && dot(l.at - eye, ahead) > pose.farFrom;
            if (l.late != late || isFar != distant)
                continue;
            glow(l);
        }
    };
    if (pose.farBlur > 0) {
        cards(0, true, false);
        halos(true);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
        blur(pose.farBlur * unit);
    }
    cards(0, false, false);
    halos(false);
    if (!room) {
        bodies.next();
        bodies.before(0, before, behind, depth, seen, figures[0]);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    } else {
        bodies.next();
        bodies.begin(0, pose.room, !pose.bodies.empty());
        const InkBodies* own = nullptr;
        for (const auto& b : pose.bodies)
            if (b.ghost <= 0)
                own = &b;
        if (own)
            bodies.trace(*own, stage, pose.shift, depth);
        bodies.draw(pose.room, own, targets[0], behind, depth, spare);
        bodies.before(0, before, behind, depth, seen, figures[0]);
        change(pose, stage, unit, true);
        if (!pose.mirrors.empty()) {
            reflect(pose, stage, unit, frame, half);
            bodies.begin(0, pose.room, !pose.bodies.empty());
        }
        if (own && pose.glow > 0)
            radiate(behind, spare, 8, pose.glow, unit);
        for (const auto& b : pose.bodies)
            if (b.ghost > 0) {
                bodies.trace(b, stage, pose.shift, depth);
                bodies.draw(pose.room, &b, targets[0], behind, depth, spare);
            }
        glViewport(0, 0, w, h);
        glEnable(GL_BLEND);
        halos(false, true);
    }
    glDisable(GL_BLEND);
    glDepthFunc(GL_GREATER);
    glEnable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
    if (!pose.wet.floors.empty())
        soak(pose, stage, unit);
    change(pose, stage, unit, false);
    for (size_t i = 0; i < pose.layers.size(); ++i)
        if (pose.layers[i].mirror)
            mirrored(*pose.layers[i].mirror, i);
        else if (!pose.layers[i].front)
            over(behind, pose.layers[i], i);
    const bool onTop =
        std::any_of(pose.cards.begin(), pose.cards.end(), [](const InkCard& c) { return c.late; });
    if (onTop) {
        glViewport(0, 0, w, h);
        glEnable(GL_BLEND);
        glDepthFunc(GL_GEQUAL);
        cards(0, false, false, true);
        glDisable(GL_BLEND);
        glDepthFunc(GL_GREATER);
        glEnable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    }
    bodies.before(1, before, behind, depth, seen, figures[0]);
    if (onTop) { // a label on a thing somebody holds
        glEnable(GL_BLEND);
        glDepthFunc(GL_GEQUAL);
        cards(1, false, false, true);
        glDepthFunc(GL_GREATER);
        glDisable(GL_BLEND);
        glEnable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    }
    check("painted set");
}
} // namespace forge
