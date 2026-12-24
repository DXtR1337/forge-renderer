// SPDX-License-Identifier: MIT
// Screen motion of the visible surface between two neighbouring shutter
// phases, in pixels. Phase j lies j steps away from phase j-1, so one
// difference gives the drift over a single gap. The fastest phase wins:
// every pixel a moving edge crosses while the shutter is open knows it.
// The central phase has no neighbour yet when it is drawn. Its surface gets
// its motion just before the next phase replaces it.
layout(local_size_x = 8, local_size_y = 8) in;
struct Tri { vec3 a; uint na; vec3 b; uint nb; vec3 c; uint nc; };
layout(std430, binding = 1) readonly buffer FixedMesh { Tri fixedTri[]; };
layout(std430, binding = 4) readonly buffer MovingMesh { Tri liveTri[]; };
layout(std430, binding = 9) readonly buffer EarlierMesh { Tri earlierTri[]; };
layout(std140, binding = 0) uniform Camera { vec4 lens[16]; };
layout(binding = 13) uniform sampler2D visibility;
layout(rgba16f, binding = 7) uniform image2D motion;
#ifdef DEPTH_LAYERS
// A defocused thing in front moves on its own: it must not drag along what
// stands behind it. The set keeps its own drift, w: 1 where none is known yet.
layout(rgba16f, binding = 6) uniform image2D motionNear;
#endif
layout(location = 0) uniform int phase;
layout(location = 1) uniform int moving; // 0: the earlier mesh has another order
layout(location = 2) uniform vec4 earlier[4];
layout(location = 6) uniform int central; // 1: visible is still the earlier phase
vec2 project(vec3 v, vec3 X, vec3 Y, vec3 Z, float focal, float width) {
    float z = dot(v, Z);
    return z < .01 ? vec2(1e9) : vec2(dot(v, X), -dot(v, Y)) / z * (focal / 36. * width);
}
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy), size = imageSize(motion);
    if (any(greaterThanEqual(ip, size))) return;
    vec4 hit = texelFetch(visibility, ip, 0);
    vec3 now, other;
    float z = 60000., width = float(size.x);
    // The camera that sees this surface, and the one a phase away.
    vec4 seen[4], away[4];
    for (int i = 0; i < 4; ++i) {
        seen[i] = central != 0 ? earlier[i] : lens[i];
        away[i] = central != 0 ? lens[i] : earlier[i];
    }
    if (hit.z == 0.) {
        vec2 uv = (vec2(ip) + .5 - .5 * vec2(size)) / width;
        vec3 d = seen[3].xyz + (seen[1].xyz * uv.x - seen[2].xyz * uv.y) * (36. / seen[0].w);
        now = seen[0].xyz + d * 1e4;
        other = away[0].xyz + d * 1e4;
    } else {
        int i = int(abs(hit.z)) - 1;
        bool live = hit.z < 0.;
        vec3 w = vec3(1. - hit.x - hit.y, hit.xy);
        Tri t = !live ? fixedTri[i] : central != 0 ? earlierTri[i] : liveTri[i];
        now = t.a * w.x + t.b * w.y + t.c * w.z;
        other = now;
        if (live && moving != 0) {
            Tri e = central != 0 ? liveTri[i] : earlierTri[i];
            other = e.a * w.x + e.b * w.y + e.c * w.z;
        }
        z = min(hit.w, 60000.);
    }
    vec2 a = project(now - seen[0].xyz, seen[1].xyz, seen[2].xyz, seen[3].xyz, seen[0].w, width);
    vec2 b = project(other - away[0].xyz, away[1].xyz, away[2].xyz, away[3].xyz, away[0].w, width);
    vec2 v = abs(a.x) > 1e8 || abs(b.x) > 1e8 ? vec2(0.) : (a - b) / float(phase);
    float l = length(v), cap = width * .0125;
    if (isnan(l) || isinf(l)) v = vec2(0.);
    else if (l > cap) v *= cap / l;
#ifdef DEPTH_LAYERS
    float circle = seen[2].w * (1. / max(z, .0001) - 1. / max(seen[1].w, .0001)) * seen[0].w * width / 36.;
    // Between one and three pixels fileLight() shares the light between the
    // sharp and the near layer. Then both of them need the drift.
    if (circle > 1.) {
        vec4 p = central == 0 ? imageLoad(motionNear, ip) : vec4(0.);
        if (central != 0 || dot(p.xy, p.xy) < dot(v, v)) imageStore(motionNear, ip, vec4(v, z, 0.));
        if (circle >= 3.) {
            if (central != 0) imageStore(motion, ip, vec4(0., 0., 60000., 1.));
            return;
        }
    } else if (central != 0) imageStore(motionNear, ip, vec4(0., 0., 60000., 0.));
    if (central == 0 && imageLoad(motion, ip).w < .5) {
#else
    if (central == 0) {
#endif
        vec4 p = imageLoad(motion, ip);
        if (dot(p.xy, p.xy) >= dot(v, v)) return;
    }
    imageStore(motion, ip, vec4(v, z, 0.));
}
