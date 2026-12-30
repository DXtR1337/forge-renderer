// SPDX-License-Identifier: MIT
#pragma once
#include "drawing.hpp"
#include "gl.hpp"
#include "inkbody.hpp"
#include <unordered_map>

namespace forge {
// Paints the set of a recorded drawing into two pictures of the size of the frame. `behind` is everything
// the figures stand in front of. `before` holds, with its cover, what stands in front of them.
class PaintedSet {
    gl::Program sky, card, halo, wash, wet, ring, layer, reach;
    gl::Texture spare, depth, nearDepth, figures[2]; // figures: how close they stand, see ink_near.glsl
    // The wet floor: the mirrored set and its blurs in half the size, brightness, places of water, rings.
    gl::Texture mirror, mirrorDepth, sharp[2], soft[2], streak, bright[2], pools, rings, noise;
    unsigned targets[6]{};
    std::vector<std::unique_ptr<gl::Texture>> soft_;
    int w = 0, h = 0;
    struct Hung {
        PicturePtr picture; // held, so that no other picture can take its address
        std::unique_ptr<gl::Texture> texture;
        unsigned used = 0;
        bool passing = false; // each frame brings another one
    };
    std::unordered_map<const Picture*, Hung> pictures;
    SetBodies bodies;
    unsigned drawn = 0;
    gl::Texture sheet[2]; // what an InkSheet adds, and what it leaves
    std::vector<std::array<std::uint16_t, 2>> laid;
    void lay(const InkSheet& s);
    const gl::Texture& texture(const PicturePtr& p, bool passing = false);
    void makeWet();
    void attach(int first, int last);
    void blur(float sigma);
    void swap();
    void soak(const InkPose& pose, const Stage& stage, float unit);
    void hang(const InkCard& c, const InkPose& pose, int layer);
    void glow(const InkHalo& l);

  public:
    gl::Texture behind, before;
    void compile(const std::filesystem::path& shaders);
    void make(int width, int height);
    // Layers are kept by their number. blurred() takes a picture out of `drawn`, over() lays one on `target`.
    void blurred(size_t number, const gl::Texture& drawn, float sigma);
    void over(gl::Texture& target, const InkLayer& l, size_t number);
    void draw(const InkPose& pose, const Stage& stage, const gl::Texture& seen, float unit);
    ~PaintedSet();
};
} // namespace forge
