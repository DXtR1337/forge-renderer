// SPDX-License-Identifier: MIT
// One workgroup per probe. Trace only the fixed set, including shadows,
// so the response is independent of the camera and the first pose rendered.
layout(location = 9) uniform vec4 volumeLow;
layout(location = 10) uniform vec4 volumeSpan;
layout(rgba32f, binding = 3) writeonly uniform image2DArray field;
layout(r32ui, binding = 4) uniform uimage2D faults;
shared vec4 red[64], green[64], blue[64];

vec3 incident(vec3 o, vec3 d) {
    for (int k = 0; k < 5; ++k) {
        Hit h = Hit(INF, -1, false, vec2(0));
        walk(o, d, false, false, h);
        if (h.i < 0)
            return atmosphere(d);
        vec3 p = o + h.t * d;
        Surf m = surface(p, d, h, max(.0001, .01 * h.t), false);
        if (m.trans > 0.) {
            o = p + d * .00038;
            continue;
        }
        vec3 glow = min(m.emit, vec3(1.8));
        if (m.type == 1. || m.type == 8.)
            return glow;
        vec3 fill = (m.albedo * (.99 - .63 * m.metal)) * mix(lens[10].rgb, lens[9].rgb, m.n.z * .45 + .55);
        return glow + min(direct(p, -d, m, square()) + fill, vec3(1.65));
    }
    return vec3(0);
}

void main() {
    ivec3 cell = ivec3(gl_WorkGroupID);
    vec3 uvw = vec3(cell) / vec3(gl_NumWorkGroups - 1u);
    vec3 o = volumeLow.xyz + uvw * volumeSpan.xyz;
    uint id = gl_WorkGroupID.x + gl_NumWorkGroups.x * (gl_WorkGroupID.y + gl_NumWorkGroups.y * gl_WorkGroupID.z);
    float start = unitRandom(hash(id + 1931u));
    int lane = int(gl_LocalInvocationIndex);
    vec4 r = vec4(0), g = vec4(0), b = vec4(0);
    for (int i = lane; i < PROBE_DIRECTIONS; i += 64) {
        seed = hash(id * uint(PROBE_DIRECTIONS) + uint(i) + 99u);
        float z = 1. - 2. * (float(i) + .5) / float(PROBE_DIRECTIONS);
        float a = 2. * PI * fract(float(i) * .618033989 + start);
        vec3 d = vec3(sqrt(max(0., 1. - z*z)) * vec2(cos(a), sin(a)), z);
        vec3 c = incident(o, d);
        if (any(isnan(c)) || any(isinf(c))) {
            imageAtomicAdd(faults, ivec2(0), 1u);
            c = vec3(0);
        }
        // Zeroth and first angular moments after a normalized cosine convolution.
        vec4 basis4 = vec4(1., 2. * d) / float(PROBE_DIRECTIONS);
        r += c.x * basis4;
        g += c.y * basis4;
        b += c.z * basis4;
    }
    red[lane] = r;
    green[lane] = g;
    blue[lane] = b;
    for (int stepWidth = 32; stepWidth > 0; stepWidth >>= 1) {
        barrier();
        if (lane < stepWidth) {
            red[lane] += red[lane + stepWidth];
            green[lane] += green[lane + stepWidth];
            blue[lane] += blue[lane + stepWidth];
        }
    }
    if (lane == 0) {
        cell.z *= 3;
        imageStore(field, cell, red[0]);
        imageStore(field, cell + ivec3(0,0,1), green[0]);
        imageStore(field, cell + ivec3(0,0,2), blue[0]);
    }
}
