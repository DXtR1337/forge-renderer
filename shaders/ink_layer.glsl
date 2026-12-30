// SPDX-License-Identifier: MIT
// Layers over a recorded drawing: figures out of focus, and sheets somebody painted. Colours are multiplied
// by their cover.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D source;
layout(binding = 1) uniform sampler2D layer;
layout(binding = 2) uniform sampler2D veil;
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(location = 0) uniform int kind; // 0 blur rows of the layer, 1 blur its columns, 2 lay it over the source, 3 with a veil
layout(location = 1) uniform float sigma;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = imageSize(dest);
    if (any(greaterThanEqual(p, extent)))
        return;
    if (kind == 3) {
        vec4 c = texelFetch(source, p, 0);
        vec2 at = (vec2(p) + .5) / vec2(extent);
        imageStore(dest, p, vec4(c.rgb * textureLod(veil, at, 0.).rgb + textureLod(layer, at, 0.).rgb, 1.));
        return;
    }
    if (kind == 2) {
        vec4 c = texelFetch(source, p, 0), l = textureLod(layer, (vec2(p) + .5) / vec2(extent), 0.);
        imageStore(dest, p, vec4(c.rgb * (1. - l.a) + l.rgb, c.a * (1. - l.a) + l.a));
        return;
    }
    // Two neighbours with one read: the sampler weighs them.
    int r = int(ceil(3. * sigma));
    vec4 sum = texelFetch(layer, p, 0);
    float total = 1.;
    vec2 way = (kind == 0 ? vec2(1., 0.) : vec2(0., 1.)) / vec2(extent), at = (vec2(p) + .5) / vec2(extent);
    for (int i = 1; i <= r; i += 2) {
        float a = exp(-.5 * float(i * i) / (sigma * sigma)), b = exp(-.5 * float((i + 1) * (i + 1)) / (sigma * sigma));
        vec2 step_ = way * (float(i) + b / (a + b));
        sum += (a + b) * (textureLod(layer, at + step_, 0.) + textureLod(layer, at - step_, 0.));
        total += 2. * (a + b);
    }
    imageStore(dest, p, sum / total);
}
