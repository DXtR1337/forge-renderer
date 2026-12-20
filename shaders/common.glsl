layout(local_size_x = 8, local_size_y = 8) in;
layout(location = 0) uniform int firstSample;
layout(location = 5) uniform int endSample;
layout(location = 1) uniform int spp;

layout(location = 3) uniform int moving;
layout(location = 4) uniform int originRow;
layout(rgba32f, binding = 0) uniform image2D accum;

#ifdef GUIDE_FILTER
#define GUIDE_FORMAT rgba32f
#else
#define GUIDE_FORMAT rgba16f
#endif
layout(GUIDE_FORMAT, binding = 1) uniform image2D ndBuffer;
layout(GUIDE_FORMAT, binding = 2) uniform image2D albedoBuffer;
layout(binding = 0) uniform sampler2DArray bank0;
layout(binding = 1) uniform sampler2DArray bank1;
layout(binding = 2) uniform sampler2DArray bank2;
layout(binding = 3) uniform sampler2DArray bank3;
layout(binding = 4) uniform sampler2DArray bank4;
layout(binding = 5) uniform sampler2DArray bank5;
struct Node {
    vec3 lo;
    int first;
    vec3 hi;
    int count;
};
// Keep shared vertices bit-identical across adjacent triangles. Subtract at use.
struct Tri {
    vec3 p;
    uint an;
    vec3 b;
    uint bn;
    vec3 c;
    uint cn;
};
struct Data {
    vec2 a;
    vec2 b;
    vec2 c;
    uint id;
    float ratio;
};
struct Material {
    vec4 base, glow, maps, surf;
};
struct Light {
    vec4 pos, flux, r, u;
};
layout(std430, binding = 0) readonly buffer A0 {
    Node node0[];
};
#ifdef SPLIT_ATTRIBUTES
struct PositionOnly {
    float ax, ay, az, bx, by, bz, cx, cy, cz;
};
struct HitDetails {
    float au, av, bu, bv, cu, cv;
    uint id;
    float ratio;
    uint an, bn, cn;
};
layout(std430, binding = 1) readonly buffer A1 { PositionOnly pos0[]; };
layout(std430, binding = 2) readonly buffer A2 { HitDetails hit0[]; };
layout(std430, binding = 3) readonly buffer A3 { Node node1[]; };
layout(std430, binding = 4) readonly buffer A4 { PositionOnly pos1[]; };
layout(std430, binding = 5) readonly buffer A5 { HitDetails hit1[]; };
Tri faceAt(bool dynamic, int i) {
    PositionOnly p = dynamic ? pos1[i] : pos0[i];
    return Tri(vec3(p.ax,p.ay,p.az), 0u, vec3(p.bx,p.by,p.bz), 0u, vec3(p.cx,p.cy,p.cz), 0u);
}
uint flagsAt(bool dynamic, int i, Tri t) {
    return dynamic ? hit1[i].an : hit0[i].an;
}
Data details(HitDetails h) {
    return Data(vec2(h.au,h.av), vec2(h.bu,h.bv), vec2(h.cu,h.cv), h.id, h.ratio);
}
Data attributesAt(bool dynamic, int i) {
    return details(dynamic ? hit1[i] : hit0[i]);
}
#else
layout(std430, binding = 1) readonly buffer A1 {
    Tri tri0[];
};
layout(std430, binding = 2) readonly buffer A2 {
    Data data0[];
};
layout(std430, binding = 3) readonly buffer A3 {
    Node node1[];
};
layout(std430, binding = 4) readonly buffer A4 {
    Tri tri1[];
};
layout(std430, binding = 5) readonly buffer A5 {
    Data data1[];
};
Tri faceAt(bool dynamic, int i) { return dynamic ? tri1[i] : tri0[i]; }
uint flagsAt(bool dynamic, int i, Tri t) { return t.an; }
Data attributesAt(bool dynamic, int i) { return dynamic ? data1[i] : data0[i]; }
#endif
layout(std430, binding = 6) readonly buffer A6 {
    Material mat[];
};
layout(std430, binding = 7) readonly buffer A7 {
    vec4 lens[16];
    Light light[];
};
const float PI = 3.14159265359;
const float INF = 1e6;
float sat(float v) {
    return clamp(v, 0., 1.);
}
float sq(float v) {
    return v * v;
}
float lumin(vec3 v) {
    return dot(v, vec3(.23, .67, .10));
}
float peak(vec3 v) {
    return max(v.x, max(v.y, v.z));
}
uint hash(uint a) {
    a ^= a >> 16;
    a *= 0x7feb352du;
    a ^= a >> 15;
    a *= 0x846ca68bu;
    return a ^ (a >> 16);
}
uint seed = 0u;
float unitRandom(uint bits) {
    // The largest uints round up to 2^32 in binary32. Never admit 1 into [0,1).
    return min(float(bits) * 2.3283064365386963e-10, uintBitsToFloat(0x3f7fffffu));
}
float rn() {
    seed = seed * 747796405u + 2891336453u;
    uint m = ((seed >> ((seed >> 28u) + 4u)) ^ seed) * 277803737u;
    return unitRandom((m >> 22u) ^ m);
}
vec2 square() {
    float u = rn();
    float v = rn();
    return vec2(u, v);
}
vec2 concentric(vec2 q) {
    float a = 6.2831853 * q.y;
    return sqrt(q.x) * vec2(cos(a), sin(a));
}
mat3 basis(vec3 n) {
    float s = n.z >= 0. ? 1. : -1., a = -1. / (s + n.z), b = n.x * n.y * a;
    return mat3(vec3(1. + s * n.x * n.x * a, s * b, -s * n.x), vec3(b, s + n.y * n.y * a, -n.y), n);
}
vec3 unpackN(uint q) {
    return (vec3(q & 1023u, (q >> 10u) & 1023u, (q >> 20u) & 1023u) - 511.) * .001956947;
}
vec4 texmap(float mid, vec2 uv, float lod) {
    int id = int(mid + .5);
    int k = id >> 12;
    vec3 f = vec3(uv, float(id & 4095));
    float l = max(0., lod + float(k) - 3.);
    if (k == 0)
        return textureLod(bank0, f, l);
    if (k == 1)
        return textureLod(bank1, f, l);
    if (k == 2)
        return textureLod(bank2, f, l);
    if (k == 3)
        return textureLod(bank3, f, l);
    if (k == 4)
        return textureLod(bank4, f, l);
    return textureLod(bank5, f, l);
}
float noise(vec3 p) {
    vec3 f = fract(p);
    ivec3 ip = ivec3(floor(p));
    f = f * f * (3. - 2. * f);
    uint h = uint(ip.x) * 311u + uint(ip.y) * 71u + uint(ip.z) * 1739u;
    vec4 v = vec4(hash(h), hash(h + 311u), hash(h + 71u), hash(h + 382u));
    h += 1739u;
    vec4 w = vec4(hash(h), hash(h + 311u), hash(h + 71u), hash(h + 382u));
    vec4 a = mix(v, w, f.z) * 2.32830643e-10;
    return mix(mix(a.x, a.y, f.x), mix(a.z, a.w, f.x), f.y);
}
#ifdef TINTED_SHADOW
vec3 filterLight;
#endif
#ifdef LATIN_SAMPLING
vec2 seqMat = vec2(0.);
#endif
struct Hit {
    float t;
    int i;
    bool dyn;
    vec2 uv;
};
// The exact child descriptor is now supplied by Hierarchy::build().
int subtree(Node n, int addr) {
#ifdef PACKED_LEAVES
    return n.first;
#else
    if (n.count < 0)
        return n.first;
    uint token =
        n.count >= 64 ? (0xc0000000u | uint(addr)) : (0x80000000u | (uint(n.count) << 24u) | uint(n.first));
    return int(token);
#endif
}
// A nearly parallel ray travels at most 1e-30 * INF on this axis.
// Scale the slab by 1e29 and widen it by 2 * INF in both directions.
// A true hit at t in [0, INF] is then inside the widened interval even if
// d is negative or signed zero. Distant parallel slabs still get culled.
vec3 reciprocalDirection(vec3 d, out vec3 padding) {
    bvec3 flatAxis = lessThan(abs(d), vec3(1e-30));
    padding = mix(vec3(0.), vec3(2. * INF), flatAxis);
    return mix(1. / mix(d, vec3(1.), flatAxis), vec3(1e29), flatAxis);
}
float bound(Node b, vec3 p, vec3 iv, vec3 padding, float end) {
    vec3 l = (b.lo - p) * iv, r = (b.hi - p) * iv;
    vec3 t0 = min(l, r) - padding;
    vec3 t1 = max(l, r) + padding;
    float tn = max(t0.x, max(t0.y, t0.z)), tf = min(t1.x, min(t1.y, t1.z));
    // Expand the far bound for roundoff on nearly coincident faces.
    return tf + abs(tf) * 4.768372e-7 >= max(tn, .00005) && tn < end ? tn : INF;
}
