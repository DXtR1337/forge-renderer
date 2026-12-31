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
    mutable std::vector<u8> rgba;
    // It comes from a file that can be read again, so its pixels leave once they are on the graphics card.
    // The one who draws then keeps it there for as long as anybody else holds this picture.
    bool passing = false;
    size_t bytes() const { return size_t(width) * size_t(height) * 4; }
};
using PicturePtr = std::shared_ptr<const Picture>;

// The light of one figure. A drawing may light its hero from a side where the set has no lamp. The first
// lamp of a pose is the light of the whole scene and throws the shadows.
struct InkLamp {
    V key{0, 0, 1}, rim{0, 0, 1}, rimColor{};
    float rimWidth = 0;   // pixels at 1080 lines
    bool shadows = false; // the figure takes the shadows of the first lamp
    V bulb{};             // where the key hangs, when it is near
    bool hangs = false;
};
// A flat painting that stands in the set. Colours of the picture are multiplied by its alpha.
struct InkCard {
    V at{}, right{1, 0, 0}, up{0, 0, 1};
    std::array<float, 4> box{}, extent{}; // left, right, bottom, top: what shows, and what the picture covers
    // One part of a card that several pictures cover. It ends sharply, the card itself softly.
    std::array<float, 4> part{{-1e6f, 1e6f, -1e6f, 1e6f}};
    V tint{1, 1, 1};
    float cover = 1, slack = .03f; // slack: how far behind another card it may lie and still show
    bool solid = true;             // hides what stands behind it
    bool late = false;             // painted last: no wash and no wet floor reaches it
    PicturePtr picture;
};
struct InkHalo {
    V at{}, color{};
    float radius = 1, strength = 0;
    bool late = false; // over the light of the room, see InkRoom
    float open = -1;   // the share of the lamp that shows, when the film knows it
};
// A change of the finished set, before the figures stand in front of it.
// What a lamp sees of the things in front of it. A shadow is one silhouette in four steps of softness, and
// how far from the lamp the things stand. A picture in front of a lamp is a cover alone.
struct InkCast {
    int width = 0, height = 0;
    std::vector<u8> cover;           // RGBA, from sharp to soft
    std::vector<std::uint16_t> away; // shares of `reach`
    V eye{}, right{}, up{}, ahead{};
    float scale = 1, middle[2]{}, corner[2]{}, whole[2]{}; // in pixels of the map; the part that is kept
    float reach = 0, grows = 0, nearest = 0, fades = 0;
    float level = 0; // above 0: the light lies only on a floor of this height, and bright paint keeps its hue
    V dark{1, 1, 1}, light{1, 1, 1}; // factors where the cover is 0 and 1
};
struct InkWash {
    enum Kind { Dim, Calm, Spot, Beam, Cast, Lamp, Band, Pool } kind = Dim;
    V color{1, 1, 1};
    float amount = 0, blur = 0, x = .5f, y = .5f; // blur in pixels at 1080 lines, x and y in frame widths
    V beyond{};                                   // Calm: only where dot(place, beyond) > from
                                                  // Spot: its middle, and `blur` is a radius in metres
    float from = -1;
    V end{}; // Beam: light in the air from `beyond` to here, x and y are its radii in metres
             // Lamp: `end` far away and `color` close to `beyond`, `blur` metres wide
             // Band: factors `color` where dot(place, beyond) > from and `end` elsewhere, `blur` metres of
             // passage, only inside of `box`; paint brighter than `amount` bends towards white everywhere
             // Pool: factors `end` outside and `color` inside, and `beyond` is added there; `from` names the
             // shape: 0 a circle on a floor, 1 what falls out of a door, 2 all that is far. `box` has its
             // numbers.
    std::array<float, 6> box{};
    bool early = false; // before a floor shows the set
    std::shared_ptr<const InkCast> cast;
};
// A body of the set. Fourteen numbers of four bytes for each triangle: three places, three normals folded
// into an octahedron, the paint with 255 as alpha when it shines by itself, and two halves: the weight of its
// strokes and the grain of the brush.
struct InkShape {
    std::vector<u32> triangles;
    V low{}, high{};
};
using InkShapePtr = std::shared_ptr<const InkShape>;
struct InkBody {
    InkShapePtr shape;
    std::array<Row, 3> rows{}; // place = dot(xyz, rest) + w
    V tint{1, 1, 1};
};
struct InkBodies {
    std::vector<InkBody> list;
    V pen{};
    float line = .013f, grain = 1; // width of a stroke in metres
    float ghost = 0;               // above 0: the set shows through, and no lamp reaches them
    V mist{};
    float mistReach = 0, mistFrom = 0; // metres until it is thick, 0 for clear air, and metres without it
};
// Lamps that light the set itself, cards and bodies. Without `lit` they only give the bodies their tones.
struct InkRoom {
    // Place, reach; colour, strength; direction of a cone, cosine of its rim; cosine where the cone is full
    // (0 for no cone), then a box that the light does not leave: x, x, y, y, z, z, and 1 when there is one.
    // The last four: the first of its shades, how many posts stand in its way, 1 with an opening, 1 for a row
    // of windows.
    std::vector<std::array<float, 24>> lamps;
    // A post: x, y, radius, softness of its shadow. An opening in the wall x = a: a, light passes below this
    // y, softness. Windows of a carriage that passes along x: its front, the edge where its light begins, y
    // of the glass, number of windows; the lower and upper border of a window and how fast both sink with
    // each metre; middle and half length of the light between them; then from where to where behind the front
    // each one goes.
    std::vector<std::array<float, 4>> shades;
    V ambient{};
    bool lit = false, walled = false;
    std::array<float, 6> walls{}; // what lies outside keeps its own light
    // An alley along x that opens to a street: up to the first of these the lamps reach everything, from the
    // second on, and before the third, the paint only takes the factor `street`.
    bool alley = false;
    std::array<float, 3> open{};
    V street{1, 1, 1};
    float shoulder = .72f;               // from this brightness on paint bends towards white
    float shineFrom = 0, shineAbove = 0; // cards brighter than this and higher than that shine by themselves
    V mist{};
    float mistReach = 0, mistFrom = 0;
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
    std::array<int, 12> materials{{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}};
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

// Wet stone: horizontal floors that show the set upside down, with puddles and with the rings of drops.
struct InkWet {
    std::vector<float> floors; // heights, the first one is the mirror. None: a dry frame
    float below = 0;           // wet only where y is smaller
    float strength = 1;
    std::array<float, 4> puddle{}; // the large one: middle and half axes
    V sky{}, edge{};               // what the water shows where no card stands, and the light on its border
    std::vector<InkCard> cards;    // already upside down, from the first painted to the last
    std::vector<InkHalo> halos;
    struct Drop {
        V at{};
        float age = 0; // from 0 to 1
    };
    std::vector<Drop> drops;
};

// Where on a floor something lies: 255 inside of a shape, 0 outside and half of that on its border.
struct InkGround {
    int width = 0, height = 0;
    float x = 0, y = 0, cell = 1; // corner of the first texel, and its size in metres. Rows go along y
    std::vector<std::uint8_t> cover;
};
using InkGroundPtr = std::shared_ptr<const InkGround>;
// A floor or the top of a table that shows the lit set upside down. Figures have no reflection in it.
struct InkMirror {
    struct Sheen {
        InkGroundPtr where; // or everywhere in the box
        std::array<float, 4> box{{-1e6f, 1e6f, -1e6f, 1e6f}};
        float strength = 0, streak = 0; // length of the streaks in pixels at 1080 lines
        bool varnish = false;           // follows the paint below it and does not darken that
    };
    float level = 0;
    std::vector<InkCard> cards; // already upside down
    std::vector<InkHalo> halos;
    bool bodies = false;
    InkRoom room; // not upside down
    float glow = 0;
    V empty{}; // where nothing stands above the floor
    std::vector<Sheen> sheens;
};
struct Pose;
// Something between the drawing and the lens, or between the drawing and its set: figures out of focus, which
// are a drawing of their own, or a sheet of paint as large as the frame.
struct InkSheet {
    static constexpr int side = 32;
    int width = 0, height = 0;
    std::vector<std::array<std::uint16_t, 2>> at; // column and row of each tile. Elsewhere the sheet is clear
    std::vector<std::uint8_t> rgba; // for each tile what is added, then what is left of everything below
};
// A pane of glass between the lens and what stands behind it: mist, drops of rain and their trails.
struct InkGlass {
    V at{}, right{1, 0, 0}, up{0, 0, 1};
    std::array<float, 4> box{}; // left, right, bottom, top in metres from `at`. Drops live in it
    std::vector<std::vector<std::array<float, 2>>> panes;            // the openings that hold the glass
    float mist = 0, streak = 0, shift = 0, strength = 1, bright = 1; // streak: a slanting light on the glass
    V tone{1, 1, 1}, mistColor{}, warm{1, 1, 1}, cold{1, 1, 1};
    float scale = 1; // of the drops
    // x to the right and z down from the top left, both over `scale`; radius, speed, chance, birthplace.
    std::vector<std::array<float, 6>> drops;
    std::vector<std::array<float, 6>> trails;  // from, to, radius, age in frames
    std::vector<std::array<float, 4>> breaths; // x, z, radius, strength
    struct Finger {
        std::vector<std::array<float, 2>> way;
        float width = 0, strength = 1;
    };
    std::vector<Finger> fingers;
    PicturePtr scratch; // over a part of the frame: how much glass is ground, its dark edge, its glint
    std::array<float, 4> scratchBox{}; // that part, left, top, width and height in 0..1 of the frame
    float scratchLight = 1;            // of the ground glass
};
// A mirror that hangs in the set. The drawing of its layer has a camera and a set of its own: it is what the
// camera sees from behind the glass, turned around.
struct InkReflection {
    V at{}, out{}, along{};     // a point of the glass, where it faces, and the way of its width
    std::array<float, 4> box{}; // the map of its cover: along the width, and in height, both from that point
    PicturePtr cover;           // red, the first row on top
    V tint{1, 1, 1};
    float share = 1, slack = .035f; // what lies this close to the glass is the glass
    // From 0 up this is a window: figures alone show in it, over what stands behind the pane, and take this
    // share of that away.
    float dims = -1;
};
struct InkLayer {
    std::shared_ptr<const Pose> pose;
    std::shared_ptr<const InkReflection> mirror;
    PicturePtr picture;
    std::shared_ptr<const InkGlass> glass;
    std::shared_ptr<const InkSheet> sheet; // instead of a picture: it may also dim each colour by itself
    float blur = 0;                        // pixels at 1080 lines
    bool front = true;
};

// The vertices of one thing in the mesh of a frame.
struct InkBlock {
    std::uint64_t name = 0;
    size_t first = 0, count = 0;
};
struct InkPose {
    int drawing = 0; // changes when the figures are drawn anew
    // Strokes and patches of tone come and go over three drawings, and one that is there leaves later than it
    // would come. For that the frames of a shot follow each other, and every vertex knows its number on its
    // thing.
    bool steady = false;
    std::uint64_t shot = 0;
    // How far the axis of the lens lies from the middle of the picture, to the right and up, in heights of
    // it.
    std::array<float, 2> shift{};
    std::array<float, 2> aim(int w, int h) const { // the same as a pixel
        return {float(w) * .5f + shift[0] * float(h), float(h) * .5f - shift[1] * float(h)};
    }
    std::vector<InkBlock> blocks;
    std::vector<u32> numbers;
    float thin = 0;                        // a stroke never gets thinner than this share of its width
    std::vector<InkStyle> styles;          // one per material
    std::vector<InkLamp> lamps;            // see InkStyle::lamp
    std::vector<PicturePtr> maps;          // see InkStyle::map
    std::vector<InkView> views;            // see InkStyle::view
    std::vector<std::vector<float>> pairs; // see InkStyle::pairs
    std::vector<InkMark> marks;            // one per vertex of the mesh
    // One number per face. 1 a palm, 2 to 7 its fingers, 9 the other palm, 10 to 14 the fingers of that.
    // 15 throws no shadow. Faces with the same number from 16 up throw none on each other. The head adds 256.
    std::vector<std::uint16_t> parts;
    std::vector<InkPen> pens;
    std::vector<InkEye> eyes;
    std::vector<InkEye> blushes; // soft colour on skin: `color` is what it takes away, `materials` the skin
    PicturePtr sky; // the whole sky behind the frame, as square roots of its colours. None: the three below
    V zenith{}, middle{}, horizon{};
    float clouds = 0, time = 0;
    V moon{}; // place
    float moonRadius = 0, moonPhase = .5f;
    std::vector<InkCard> cards; // from the first painted to the last
    size_t keep =
        size_t(768) << 20; // bytes of cards that stay on the graphics card although no frame shows them now
    std::vector<InkHalo> halos;
    std::vector<InkBodies> bodies;
    InkRoom room;
    std::vector<InkMirror> mirrors;
    float glow = 0; // light around bodies that shine by themselves
    std::vector<InkWash> washes;
    InkWet wet;                           // before the washes
    std::vector<InkLayer> layers;         // from the farthest to the closest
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
// Clouds of 512 by 512 numbers from 0 to 1, their largest patch in texels and how far it is drawn out along
// x.
std::vector<float> clouds(unsigned seed, double patch, double wide = 1);
// The grain of the film: one sheet, 256 pixels wider and higher than the picture. Each frame shows another
// part of it, so computers that share a film leave the same grain.
std::vector<float> paper(int width, int height);
std::array<int, 2> paperShift(int frame);
} // namespace forge
