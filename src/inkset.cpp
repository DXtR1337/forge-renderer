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
}
void PaintedSet::make(int width, int height) {
    w = width;
    h = height;
    for (Texture* t : {&behind, &before, &spare})
        t->make(15, w, h, GL_RGBA16F);
    for (Texture* t : {&depth, &nearDepth})
        t->make(15, w, h, GL_DEPTH_COMPONENT32F);
    glGenFramebuffers(3, targets);
    const std::pair<const Texture*, const Texture*> parts[]{
        {&behind, &depth}, {&before, &nearDepth}, {&behind, nullptr}}; // the last one may read the depth
    for (int i = 0; i < 3; ++i) {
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
        glDeleteFramebuffers(3, targets);
}
const Texture& PaintedSet::texture(const Picture& p) {
    auto& t = pictures[&p];
    if (!t) {
        t = std::make_unique<Texture>();
        t->make(0, p.width, p.height, GL_RGBA8, 0, true);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p.width, p.height, GL_RGBA, GL_UNSIGNED_BYTE, p.rgba.data());
        glGenerateMipmap(GL_TEXTURE_2D);
        check("painted card");
    }
    return *t;
}
void PaintedSet::swap() {
    // `behind` stays attached to the framebuffers, so the result goes back into it.
    glCopyImageSubData(spare.id, GL_TEXTURE_2D, 0, 0, 0, 0, behind.id, GL_TEXTURE_2D, 0, 0, 0, 0, w, h, 1);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_TEXTURE_UPDATE_BARRIER_BIT |
                    GL_FRAMEBUFFER_BARRIER_BIT);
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
void PaintedSet::draw(const InkPose& pose, const Stage& stage, const Texture& seen, float unit) {
    const V eye = stage.rows[0].xyz, ahead = stage.rows[3].xyz;
    std::set<const Picture*> used;
    for (const auto& c : pose.cards)
        used.insert(c.picture.get());
    for (auto it = pictures.begin(); it != pictures.end();)
        it = used.count(it->first) ? std::next(it) : pictures.erase(it);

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
    auto distance = [&](V p) { return length(p - eye); };
    // The film measures a card from the eye to the closest point of what it shows.
    auto isFar = [&](const InkCard& c) {
        const float x = std::clamp(dot(eye - c.at, c.right), c.box[0], c.box[1]),
                    y = std::clamp(dot(eye - c.at, c.up), c.box[2], c.box[3]);
        return pose.farBlur > 0 && distance(c.at + c.right * x + c.up * y) > pose.farFrom;
    };
    auto cards = [&](int layer, bool distant, bool every) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[layer]);
        glEnable(GL_DEPTH_TEST);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        card.use();
        seen.unit(1);
        for (const auto& c : pose.cards) {
            if (!every && isFar(c) != distant)
                continue;
            texture(*c.picture).unit(0);
            place(0, c.at);
            place(1, c.right);
            place(2, c.up);
            place(3, c.box);
            place(4, c.extent);
            place(5, c.tint, c.cover);
            glUniform1f(6, c.slack);
            glUniform1i(7, layer);
            place(8, pose.mist, pose.mistDensity);
            glUniform1f(9, pose.mistFrom);
            glDepthMask(0);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDepthMask(1);
            if (!c.solid)
                continue;
            glUniform1i(7, layer | 2);
            glColorMask(0, 0, 0, 0);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glColorMask(1, 1, 1, 1);
        }
        glDisable(GL_DEPTH_TEST);
    };
    auto halos = [&](bool distant) {
        glBindFramebuffer(GL_FRAMEBUFFER, targets[2]);
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
        halo.use();
        depth.unit(0);
        for (const auto& l : pose.halos) {
            const bool isFar = pose.farBlur > 0 && dot(l.at - eye, ahead) > pose.farFrom;
            if (isFar != distant)
                continue;
            place(0, l.at, l.radius);
            place(1, l.color, l.strength);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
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
    cards(1, false, true);
    glDisable(GL_BLEND);
    glDepthFunc(GL_GREATER);
    glEnable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
    for (const auto& c : pose.washes) {
        if (c.kind == InkWash::Dim)
            blur(c.blur * unit);
        wash.use();
        glUniform1i(0, c.kind == InkWash::Dim ? 2 : 3);
        place(1, c.color, c.amount);
        glUniform4f(2, c.x, c.y, 0, 0);
        place(3, c.beyond, c.from);
        behind.unit(0);
        depth.unit(1);
        spare.image(0);
        dispatch(w, h);
        swap();
    }
    check("painted set");
}
} // namespace forge
