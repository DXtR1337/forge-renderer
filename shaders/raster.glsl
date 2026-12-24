// SPDX-License-Identifier: MIT
// Rasterize into a top-down visibility buffer. The compute pass fetches
// the exact same triangle/material records used for secondary intersections.
#ifdef VERTEX_PASS
struct VisibilityTriangle {
    vec3 a; uint na;
    vec3 b; uint nb;
    vec3 c; uint nc;
};
layout(std430, binding=1) readonly buffer FixedMesh { VisibilityTriangle fixedTri[]; };
layout(std430, binding=4) readonly buffer MovingMesh { VisibilityTriangle liveTri[]; };
layout(std140, binding=0) uniform Camera { vec4 lens[16]; };
layout(location=0) uniform int fixedCount;
layout(location=1) uniform vec4 sensor;
layout(location=2) uniform vec4 sizeAndClip;
layout(location=0) out vec2 bary;
layout(location=1) flat out float face;
void main() {
    int element = gl_VertexID / 3, k = gl_VertexID % 3;
    bool live = element >= fixedCount;
    int index = live ? element - fixedCount : element;
    VisibilityTriangle tri = live ? liveTri[index] : fixedTri[index];
    vec3 p = k == 0 ? tri.a : k == 1 ? tri.b : tri.c;
    bary = vec2(k == 1 ? 1. : 0., k == 2 ? 1. : 0.);
    face = float(index + 1) * (live ? -1. : 1.);

    // Invert the thin-lens ray projection at this sample of both the film
    // and the aperture. Clip in homogeneous space with reversed infinite Z.
    vec3 X = lens[1].xyz, Y = lens[2].xyz, Z = lens[3].xyz;
    vec2 offset = lens[2].w * sensor.zw * vec2(1.,.8);
    vec3 v = p - (lens[0].xyz + X * offset.x + Y * offset.y);
    // Imported camera axes are orthonormal up to a small tolerance. Use
    // their true inverse instead of transposing a slightly skewed camera.
    vec3 local = inverse(mat3(X, Y, Z)) * v;
    float depth = local.z;
    vec2 xy = local.xy + offset * (depth / max(.01, lens[1].w));
    vec2 dim = sizeAndClip.xy;
    vec2 scale = vec2(1., -dim.x / dim.y) * (lens[0].w / 18.);
    gl_Position = vec4(scale * xy + depth * ((1. - 2. * sensor.xy) / dim), sizeAndClip.z, depth);
}
#else
layout(location=0) in vec2 bary;
layout(location=1) flat in float face;
layout(location=0) out vec4 pixel;
void main() {
    pixel = vec4(bary, face, 1. / gl_FragCoord.w);
}
#endif
