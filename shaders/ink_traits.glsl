// SPDX-License-Identifier: MIT
// What a recorded drawing knows about a field beyond its paint. A field is a material plus one, and the
// lamps, maps and tables come with each frame. Scenes without a record compile none of this.
#ifdef PAINTED
struct Trait {
    uvec4 kin;  // field whose tone it shares, lamp, 1 + table of strokes, row in that table
    uvec4 map;  // 1 + map by UV, 1 + map over it, first field they name, first view and 65536 * views
    vec4 feel;  // blur of its tone, smallest patch, step in depth that draws a stroke, fixed tone above -5
    vec4 span;  // heights at rest, body whose patches are measured together, how much deeper a step between those heights is
    vec4 edge;  // where the front of the face begins at rest, reach of the head behind it or 0 for no rim of its
};              // own, 1 for skin, which always belongs to the head, name of the paint in every frame
struct Lamp {
    vec4 key;   // direction, 1 when the figure takes shadows
    vec4 rim;   // direction, width in pixels
    vec4 color;
    vec4 bulb;  // where it hangs, 1 when it is near enough for every point to have its own direction
};
struct Mark { vec3 rest; uint over; };
layout(std430, binding = 7) readonly buffer Traits { Trait trait[]; };
uint leadOf(uint field) { return trait[field].kin.x; }
#else
uint leadOf(uint field) { return field; }
#endif
