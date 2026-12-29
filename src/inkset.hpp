// SPDX-License-Identifier: MIT
#pragma once
#include "drawing.hpp"
#include "gl.hpp"
#include <unordered_map>

namespace forge {
// Paints the set of a recorded drawing into two pictures of the size of the frame. `behind` is everything
// the figures stand in front of. `before` holds, with its cover, what stands in front of them.
class PaintedSet {
    gl::Program sky, card, halo, wash;
    gl::Texture spare, depth, nearDepth;
    unsigned targets[3]{};
    int w = 0, h = 0;
    std::unordered_map<const Picture*, std::unique_ptr<gl::Texture>> pictures;
    const gl::Texture& texture(const Picture& p);
    void blur(float sigma);
    void swap();

  public:
    gl::Texture behind, before;
    void compile(const std::filesystem::path& shaders);
    void make(int width, int height);
    void draw(const InkPose& pose, const Stage& stage, const gl::Texture& seen, float unit);
    ~PaintedSet();
};
} // namespace forge
