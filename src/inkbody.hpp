// SPDX-License-Identifier: MIT
#pragma once
#include "drawing.hpp"
#include "gl.hpp"
#include <map>

namespace forge {
// Bodies of a painted set and the light of its lamps. Works on the pictures of PaintedSet: colour and depth.
class SetBodies {
    gl::Program body, edge, spread, front, shade, light;
    // The samples of one picture: the set itself, or its reflection.
    struct Map {
        gl::Texture depth, paint, shape, pen, marks, strokes, cards;
        gl::Buffer lamps, shades;
        unsigned target = 0;
        int w = 0, h = 0;
        bool traced = false; // bodies stand in this frame
    } maps[2];
    Map* m = maps;
    gl::Texture noise;
    struct Kept {
        InkShapePtr shape;
        std::unique_ptr<gl::Buffer> triangles;
        unsigned used = 0;
    };
    std::map<const InkShape*, Kept> kept;
    unsigned drawn = 0;
    void make();
    const Kept& triangles(const InkShapePtr& p);

  public:
    void compile(const std::filesystem::path& shaders);
    void size(int map, int width, int height) {
        maps[map].w = width;
        maps[map].h = height;
    }
    void next(); // frame
    // What follows works on this map, in this light. The frame block has to have the same size.
    void begin(int map, const InkRoom& room, bool bodies);
    // The bodies as draw() lit them, alpha a half where they shine by themselves. Two samples to a pixel.
    const gl::Texture& samples() const { return m->marks; }
    // Bodies on the doubled map, unless a card hides them, and where their strokes run.
    void trace(const InkBodies& bodies, const Stage& stage, std::array<float, 2> shift,
               const gl::Texture& far_);
    // One layer of the set: its cards in the light of the lamps and the bodies traced last. `color` and
    // `far_` are attached to `frame`, `spare` takes a copy of the colour. A reflection hangs upside down
    // below `level`.
    void draw(const InkRoom& room, const InkBodies* bodies, unsigned frame, const gl::Texture& color,
              const gl::Texture& far_, const gl::Texture& spare, const float* level = nullptr);
    // The part of the set before the figures. 0 marks it after the bodies were drawn, 1 colours it in the
    // end.
    void before(int kind, const gl::Texture& picture, const gl::Texture& behind, const gl::Texture& far_,
                const gl::Texture& seen, const gl::Texture& figures);
    ~SetBodies() {
        for (Map& i : maps)
            if (i.target)
                gl::glDeleteFramebuffers(1, &i.target);
    }
};
} // namespace forge
