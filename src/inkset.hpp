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
    gl::Program sky, card, halo, wash, wet, ring, layer, reach, glow_, sheen, pane, trail, drop;
    gl::Texture spare, depth, nearDepth, figures[2]; // figures: how close they stand, see ink_near.glsl
    // The wet floor: the mirrored set and its blurs in half the size, brightness, places of water, rings.
    gl::Texture mirror, mirrorDepth, sharp[2], soft[2], streak, bright[2], pools, rings, noise;
    gl::Texture shine[3]; // light around bodies, in a quarter of the size
    struct Laid {
        InkGroundPtr shape;
        std::unique_ptr<gl::Texture> texture;
    };
    std::unordered_map<const InkGround*, Laid> grounds;
    unsigned targets[6]{};
    std::vector<std::unique_ptr<gl::Texture>> soft_;
    // Glass: a small copy with its blur, the picture through the plate, trails, drops, and what they are made
    // of.
    gl::Texture small[2], plate, trailed, dropped, patchy;
    gl::Buffer marks, edges, breaths;
    unsigned marked[2]{};
    gl::Texture cast[2]; // what stands before a lamp, and how far from it
    std::shared_ptr<const InkCast> thrown;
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
    void throwOn(const std::shared_ptr<const InkCast>& c);
    const gl::Texture& texture(const PicturePtr& p, bool passing = false);
    void makeMirror();
    void makeWet();
    void reflect(const InkPose& pose, const Stage& stage, float unit, const gl::Buffer& frame,
                 const gl::Buffer& half);
    void radiate(gl::Texture& picture, gl::Texture& spare_, int perTexel, float amount, float unit);
    void attach(int first, int last);
    void blur(float sigma);
    void swap();
    void soak(const InkPose& pose, const Stage& stage, float unit);
    void change(const InkPose& pose, const Stage& stage, float unit, bool early); // the washes
    void hang(const InkCard& c, const InkPose& pose, int layer);
    void glow(const InkHalo& l);
    gl::Texture& kept(size_t number);
    void mirrored(const InkReflection& m, size_t number);

  public:
    gl::Texture behind, before;
    void compile(const std::filesystem::path& shaders);
    void make(int width, int height);
    // Layers are kept by their number. blurred() takes a picture out of `drawn`, over() lays one on `target`.
    void blurred(size_t number, const gl::Texture& drawn, float sigma);
    void over(gl::Texture& target, const InkLayer& l, size_t number);
    void keep(size_t number, const gl::Texture& drawn); // as it is
    // `seen` is the doubled map of the figures: who stands closer than the glass stays clear.
    void look(gl::Texture& target, const InkGlass& g, const Stage& stage, std::array<float, 2> aim,
              const gl::Texture& seen, float unit);
    // `frame` is the block of the shaders, `half` the same for a picture of half the size. `again`: another
    // set of the same frame came before this one.
    void draw(const InkPose& pose, const Stage& stage, const gl::Texture& seen, float unit,
              const gl::Buffer& frame, const gl::Buffer& half, bool again = false);
    ~PaintedSet();
};
} // namespace forge
