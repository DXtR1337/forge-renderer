// SPDX-License-Identifier: MIT
// Depth along the key light. One direction for the whole drawing, the way a cel is painted.
#ifdef VERTEX_PASS
layout(std430, binding = 1) readonly buffer Faces { uvec4 face[]; };
layout(std430, binding = 2) readonly buffer Vertices { Vertex vertex[]; };
layout(location = 0) uniform int wide;
void main() {
    uvec4 f = face[gl_VertexID / 3];
    gl_Position = vec4(2., 2., 0., 1.);
    if (f.w == 0u)
        return;
    vec3 p = vertex[f[gl_VertexID % 3]].a.xyz;
    vec4 map = wide == 1 ? mapFar : mapNear;
    vec3 d = p - map.xyz;
    gl_Position = vec4(dot(d, sunX.xyz) / map.w, dot(d, sunY.xyz) / map.w,
                       (dot(p, key.xyz) - mapSpan.x) / (mapSpan.y - mapSpan.x), 1.);
}
#else
void main() {}
#endif
