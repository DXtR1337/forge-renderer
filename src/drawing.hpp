// SPDX-License-Identifier: MIT
#pragma once
#include "scene.hpp"
#include <algorithm>
#include <memory>

// What a recorded scene (record.hpp) knows about its drawing beyond one style per material. Colours are
// display values, lengths are metres, Z is up. Only --path ink looks at any of it.
namespace forge {
struct Picture {
    int width = 0, height = 0;
    std::vector<u8> rgba;
};
using PicturePtr = std::shared_ptr<const Picture>;

// The light of one figure. A drawing may light its hero from a side where the set has no lamp. The first
// lamp of a pose is the light of the whole scene and throws the shadows.
struct InkLamp {
    V key{0, 0, 1}, rim{0, 0, 1}, rimColor{};
    float rimWidth = 0;   // pixels at 1080 lines
    bool shadows = false; // the figure takes the shadows of the first lamp
};
// A flat painting that stands in the set. Colours of the picture are multiplied by its alpha.
struct InkCard {
    V at{}, right{1, 0, 0}, up{0, 0, 1};
    std::array<float, 4> box{}, extent{}; // left, right, bottom, top: what shows, and what the picture covers
    V tint{1, 1, 1};
    float cover = 1, slack = .03f; // slack: how far behind another card it may lie and still show
    bool solid = true;             // hides what stands behind it
    PicturePtr picture;
};
struct InkHalo {
    V at{}, color{};
    float radius = 1, strength = 0;
};
// A change of the finished set, before the figures stand in front of it.
struct InkWash {
    enum Kind { Dim, Calm } kind = Dim;
    V color{1, 1, 1};
    float amount = 0, blur = 0, x = .5f, y = .5f; // blur in pixels at 1080 lines, x and y in frame widths
    V beyond{};                                   // Calm: only where dot(place, beyond) > from
    float from = -1;
};
// A stroke that is part of a body, such as the fold of a knuckle. Widths are pixels at 1080 lines.
struct InkPen {
    V a{}, b{};
    float from = 0, to = 0, cover = 1; // half widths at both ends
    float slack = .0045f;              // how far below the surface it still shows
};
// Light around an eye. It fades with the part of the iris that is hidden.
struct InkEye {
    V at{}, color{};
    float radius = .01f, strength = 1, open = 1;
    std::array<int, 5> materials{{-1, -1, -1, -1, -1}};
};
struct InkMark {
    V rest{};     // place of the vertex on the body at rest
    u32 over = 0; // its place on InkStyle::over, two 16-bit fractions, or 0 where that map ends
};
inline u32 inkOver(float u, float v) {
    auto part = [](float a) { return u32(std::clamp(a, 0.f, 1.f) * 65535.f + .5f); };
    return std::max(1u, part(u) | part(v) << 16);
}

// Paint on a body as one camera saw it. Red, green and blue as in InkStyle::map; alpha: 0 for not seen, 255
// for seen and unchanged, else 1 + 253 * (depth - from) / range.
struct InkView {
    V right, down, ahead; // rows that take a place in the world to samples and depth,
    V at;                 // and what they add: x = (right.p + at.x) / (ahead.p + at.z)
    float from = 0, range = 1;
    int map = 0; // in InkPose::maps
};

struct InkPose {
    int drawing = 0;                       // changes when the figures are drawn anew
    std::vector<InkStyle> styles;          // one per material
    std::vector<InkLamp> lamps;            // see InkStyle::lamp
    std::vector<PicturePtr> maps;          // see InkStyle::map
    std::vector<InkView> views;            // see InkStyle::view
    std::vector<std::vector<float>> pairs; // see InkStyle::pairs
    std::vector<InkMark> marks;            // one per vertex of the mesh
    // One number per face. 1 a palm, 2 to 7 its fingers, 9 the other palm, 10 to 14 the fingers of that.
    // 15 throws no shadow. Faces with the same number from 16 up throw none on each other.
    std::vector<u8> parts;
    std::vector<InkPen> pens;
    std::vector<InkEye> eyes;
    V zenith{}, middle{}, horizon{};
    float clouds = 0, time = 0;
    V moon{}; // place
    float moonRadius = 0, moonPhase = .5f;
    std::vector<InkCard> cards; // from the first painted to the last
    std::vector<InkHalo> halos;
    std::vector<InkWash> washes;
    float farFrom = 0, farBlur = 0;       // what stands farther is blurred, pixels at 1080 lines
    float line = 1;                       // width of all strokes
    float shortest = 0;                   // strokes from a step in depth that cover less are dropped
    unsigned press = 0;                   // seed of the noise that presses the pen, see pressure()
    int frame = 0;                        // number of the frame in the film. The grain follows it
    float bloom = .35f, bloomFrom = .82f; // strength and the brightness where it starts
    float vignette = .18f, grain = .016f;
    V mist{}; // over the cards: colour, share per metre and where it starts
    float mistDensity = 0, mistFrom = 0;
};
// Normal numbers, the same ones NumPy's RandomState(seed) draws. A record keeps only the seed.
std::vector<float> pressure(unsigned seed, size_t count);
// The grain of the film: one sheet, 256 pixels wider and higher than the picture. Each frame shows another
// part of it, so computers that share a film leave the same grain.
std::vector<float> paper(int width, int height);
std::array<int, 2> paperShift(int frame);
} // namespace forge
