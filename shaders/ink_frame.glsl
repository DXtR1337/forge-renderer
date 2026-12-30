// SPDX-License-Identifier: MIT
// Everything the drawing passes share. Mirrored by struct Frame in ink.cpp.
layout(std140, binding = 0) uniform Frame {
    vec4 size;     // width, height, nearest depth, lines / 1080
    vec4 eye;      // position, focal length in output pixels
    vec4 right;    // axis, width of a stroke in pixels
    vec4 up;       // axis, blur of the field masks in pixels
    vec4 ahead;    // axis, number of the held drawing
    vec4 key;      // towards the key light, blur of a tone in pixels
    vec4 rim;      // towards the rim light, width in pixels
    vec4 rimColor; // display colour, 1 when shadows are cast
    vec4 sunX;     // first axis of the shadow maps, texels along an edge
    vec4 sunY;     // second axis, gap in metres that draws a line inside one field
    vec4 mapNear;  // centre of the map around the moving mesh, half its edge
    vec4 mapFar;   // the same around the whole set
    vec4 mapSpan;  // lowest and highest position along the key light, noise in a stroke, smallest patch
    vec4 zenith, horizon; // colours; what is known of the frame before, see ink.cpp, and the thinnest stroke
    vec4 mist;     // display colour, density per metre
    vec4 finish;   // bloom, grain, vignette, frame number
    vec4 keyColor; // display colour of the key light
    vec4 aim;      // the pixel that lies straight ahead, in a shifted frame not the middle one
};
// Positions on the doubled map in 1/16384 of a sample. A float would leave 1/2000 of a sample at the
// right edge of a wide frame, and an outline would tremble when the camera creeps.
struct Point { ivec2 at; float q; float unused; };
struct Vertex { vec4 a, b; }; // position and normal.x, normal.yz and uv
struct Ink {
    vec4 light; // colour, weight of its strokes
    vec4 shade; // colour, tone where light ends
    vec4 deep;  // colour, tone where deep shade begins
    vec4 line;  // colour, 1 for the moving mesh
    vec4 more;  // rim, 1 when unlit, how firmly a thin shape holds, how much of the key colour it takes
};
const float UNIT = 16384.;
// Where a sample of the doubled map looks. In a plain grid the four samples of a pixel stand in two
// columns, and a nearly upright edge jumps by half a pixel while the camera creeps. Here each has a
// column and a row of its own, and the pattern shifts over four pixels, so the edge moves in steps of a
// sixteenth. No sample leaves its cell by more than SPREAD.
const float SPREAD = .4375;
ivec2 sampleAt(ivec2 c) {
    ivec2 odd = c & 1, turn = (c >> 1).yx & 3;
    ivec2 grid = ivec2(odd.y == 0 ? 4096 : -4096, odd.x == 0 ? -4096 : 4096);
    return c * int(UNIT) + int(UNIT) / 2 + grid + turn * 2048 - 3072;
}
