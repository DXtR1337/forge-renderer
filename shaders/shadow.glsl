// SPDX-License-Identifier: MIT
// A depth-array slice per point-light face or a single orthographic slice
// for a distant source. Rows match mapVisibility() in mapped.glsl.
#ifdef VERTEX_PASS
struct Face { vec3 a; uint na; vec3 b; uint nb; vec3 c; uint nc; };
layout(std430,binding=1) readonly buffer F { Face fixedTri[]; };
layout(std430,binding=4) readonly buffer M { Face liveTri[]; };
struct Emitter { vec4 pos, flux, r, u; };
layout(std140,binding=0) uniform Stage { vec4 lens[16]; Emitter source[32]; };
layout(location=0) uniform int fixedCount;
layout(location=1) uniform int lampIndex;
layout(location=2) uniform int faceIndex;
layout(location=3) uniform vec4 sphere;
#ifdef CUTOUT_SHADOW
layout(location=0) out vec2 bary;
layout(location=1) flat out int tag;
#endif
void main() {
    int element = gl_VertexID / 3, k = gl_VertexID % 3;
    bool live = element >= fixedCount;
    int index = live ? element - fixedCount : element;
    Face tri = live ? liveTri[index] : fixedTri[index];
    vec3 p = k == 0 ? tri.a : k == 1 ? tri.b : tri.c;
#ifdef CUTOUT_SHADOW
    tag = (tri.na & 0x80000000u) == 0u ? 0 : (live ? -index - 1 : index + 1);
    bary = vec2(k == 1 ? 1. : 0., k == 2 ? 1. : 0.);
#endif
    vec4 l = source[lampIndex].pos;
    if (l.w < 0.) {
        vec3 n = normalize(l.xyz);
        float s = n.z >= 0. ? 1. : -1., a = -1. / (s + n.z), b = n.x * n.y * a;
        vec3 u = vec3(1. + s * n.x * n.x * a, s * b, -s * n.x);
        vec3 v = vec3(b, s + n.y * n.y * a, -n.y);
        vec3 q = (p - sphere.xyz) / sphere.w;
        gl_Position = vec4(dot(q,u), dot(q,v), .5 + .5 * dot(q,n), 1.);
    } else {
        vec3 delta = p - l.xyz;
        int axis = faceIndex / 2;
        float z = (faceIndex % 2 == 0) ? delta[axis] : -delta[axis];
        vec2 uv = axis == 0 ? delta.yz : axis == 1 ? delta.zx : delta.xy;
        // A 1/8-face apron on each side keeps the entire PCSS disk in
        // this projection, including corner taps on a 45-degree seam.
        gl_Position = vec4(uv * .8, .0001, z);
    }
}
#else
#ifdef CUTOUT_SHADOW
layout(location=0) in vec2 bary;
layout(location=1) flat in int tag;
struct Data { vec2 a, b, c; uint id; float ratio; };
struct Material { vec4 base, glow, maps, surf; };
layout(std430,binding=2) readonly buffer D0 { Data data0[]; };
layout(std430,binding=5) readonly buffer D1 { Data data1[]; };
layout(std430,binding=6) readonly buffer Materials { Material mat[]; };
layout(binding = 0) uniform sampler2DArray bank0;
layout(binding = 1) uniform sampler2DArray bank1;
layout(binding = 2) uniform sampler2DArray bank2;
layout(binding = 3) uniform sampler2DArray bank3;
layout(binding = 4) uniform sampler2DArray bank4;
layout(binding = 5) uniform sampler2DArray bank5;
float alpha(int id, vec2 uv) {
    vec3 q = vec3(uv, float(id & 4095));
    int k = id >> 12;
    if (k == 0) return textureLod(bank0, q, 0.).a;
    if (k == 1) return textureLod(bank1, q, 0.).a;
    if (k == 2) return textureLod(bank2, q, 0.).a;
    if (k == 3) return textureLod(bank3, q, 0.).a;
    if (k == 4) return textureLod(bank4, q, 0.).a;
    return textureLod(bank5, q, 0.).a;
}
#endif
void main() {
#ifdef CUTOUT_SHADOW
    if (tag != 0) {
        Data f = tag > 0 ? data0[tag-1] : data1[-tag-1];
        Material m = mat[f.id & 8191u];
        vec2 uv = f.a * (1. - bary.x - bary.y) + f.b * bary.x + f.c * bary.y;
        if (m.surf.x == 9. || alpha(int(m.maps.x + .5), uv) < m.surf.y)
            discard;
    }
#endif
}
#endif
