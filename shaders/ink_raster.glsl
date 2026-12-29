// SPDX-License-Identifier: MIT
// Visibility on a doubled map: number of the triangle and inverse depth. The hardware snaps vertices to
// 1/256 of a sample, which is enough for a photograph and too coarse for an outline that has to stay
// still. So each triangle is drawn enlarged and the fragment decides by the exact edges at its sample.
#ifdef VERTEX_PASS
layout(std430, binding = 0) readonly buffer Points { Point point[]; };
layout(std430, binding = 1) readonly buffer Faces { uvec4 face[]; };
layout(location = 0) flat out int id;
layout(location = 1) flat out ivec2 origin;
layout(location = 2) flat out vec4 edges;
layout(location = 3) flat out vec3 depth;
void main() {
    id = gl_VertexID / 3;
    int n = gl_VertexID % 3;
    uvec4 f = face[id];
    Point a = point[f.x], b = point[f.y], c = point[f.z];
    origin = a.at;
    depth = vec3(a.q, b.q, c.q);
    edges = vec4(0.);
    gl_Position = vec4(2., 2., 0., 1.);
    vec2 u = vec2(b.at - a.at) / UNIT, v = vec2(c.at - a.at) / UNIT;
    float area = u.x * v.y - v.x * u.y;
    if (f.w == 0u || min(a.q, min(b.q, c.q)) <= 0. || abs(area) < 1e-9)
        return;
    edges = vec4(v.y, -v.x, -u.y, u.x) / area;
    // How far each barycentric coordinate has to grow to move its edge past every sample it may reach.
    const float reach = SPREAD * 1.4143 + 1. / 64.;
    vec3 grow = vec3(length(v - u), length(v), length(u)) * reach / abs(area);
    vec2 p;
    if (max(grow.x, max(grow.y, grow.z)) < .75) {
        vec3 w = -grow;
        w[n] = 1. + grow[(n + 1) % 3] + grow[(n + 2) % 3];
        p = u * w.y + v * w.z;
    } else {
        // Smaller than a few samples or a splinter: the corner triangle that holds its box.
        vec2 low = min(vec2(0.), min(u, v)) - reach, high = max(vec2(0.), max(u, v)) + reach;
        p = low + (high - low) * vec2(n == 1 ? 2. : 0., n == 2 ? 2. : 0.);
    }
    p += vec2(a.at) / UNIT;
    gl_Position = vec4(p / size.xy - 1., 0., 1.);
}
#else
layout(location = 0) flat in int id;
layout(location = 1) flat in ivec2 origin;
layout(location = 2) flat in vec4 edges;
layout(location = 3) flat in vec3 depth;
layout(location = 0) out vec2 seen;
void main() {
    vec2 p = vec2(sampleAt(ivec2(gl_FragCoord.xy)) - origin) / UNIT;
    float w1 = p.x * edges.x + p.y * edges.y, w2 = p.x * edges.z + p.y * edges.w;
    if (w1 < -1e-6 || w2 < -1e-6 || w1 + w2 > 1.000001)
        discard;
    float q = depth.x + (depth.y - depth.x) * w1 + (depth.z - depth.x) * w2;
    seen = vec2(float(id + 1), q);
    gl_FragDepth = q * size.z;
}
#endif
