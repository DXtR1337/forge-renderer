// SPDX-License-Identifier: MIT
// One over the distance of the closest figure in each pixel. Around a figure it reaches a little further, as
// far as the outline does: whatever hides the figure has to hide the outer half of its strokes as well.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D source; // the doubled map of the figures, then the first pass
layout(r32f, binding = 0) writeonly uniform image2D dest;
layout(location = 0) uniform int pass_;
layout(location = 1) uniform int reach;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = imageSize(dest);
    if (any(greaterThanEqual(p, extent)))
        return;
    float own = 0., around = 0.;
    if (pass_ == 0) {
        for (int i = 0; i < 4; ++i) {
            vec2 s = texelFetch(source, 2 * p + ivec2(i & 1, i >> 1), 0).rg;
            own = max(own, s.x > 0. ? s.y : 0.);
        }
        imageStore(dest, p, vec4(own));
        return;
    }
    // The sign tells the second direction which numbers came from beside the figure.
    own = texelFetch(source, p, 0).r;
    if (own <= 0.) {
        for (int i = -reach; i <= reach; ++i)
            around = max(around, abs(texelFetch(source, clamp(p + (pass_ == 1 ? ivec2(i, 0) : ivec2(0, i)), ivec2(0), extent - 1), 0).r));
        own = pass_ == 1 ? -around : around;
    }
    imageStore(dest, p, vec4(own));
}
