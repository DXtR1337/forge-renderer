// SPDX-License-Identifier: MIT
// Screen-space subsurface scattering for skin (material type 4), run on the
// demodulated irradiance inside the reconstruction chain, so the albedo
// guide puts pores and freckles back on top. Separable: one pass
// along x, one along y. Red travels furthest, blue least. Only skin gathers
// from skin at a similar depth; anything else contributes its centre.
layout(local_size_x = 8, local_size_y = 8) in;
layout(location = 0) uniform int axis;
layout(location = 1) uniform float strength;
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(binding = 7) uniform sampler2D geometry;
layout(binding = 8) uniform sampler2D albedo;
layout(binding = 12) uniform sampler2D prev;
struct Light { vec4 pos, flux, r, u; };
layout(std140, binding = 0) uniform StageBlock { vec4 lens[16]; Light light[32]; };
bool isSkin(ivec2 q) { return texelFetch(albedo, q, 0).w < 0.; }
// Two-Gaussian diffusion profile per channel, widths in metres.
vec3 profile(float x2) {
    const vec3 nearW = vec3(.0009, .00052, .00030), farW = vec3(.0034, .0015, .00080);
    const vec3 nearK = vec3(.52, .70, .86);
    vec3 a = exp(-x2 / (2. * nearW * nearW)) / nearW;
    vec3 b = exp(-x2 / (2. * farW * farW)) / farW;
    return nearK * a + (1. - nearK) * b;
}
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy), size = imageSize(dest);
    if (any(greaterThanEqual(ip, size))) return;
    vec4 centre = texelFetch(prev, ip, 0);
    if (strength <= 0. || !isSkin(ip)) { imageStore(dest, ip, centre); return; }
    float z = texelFetch(geometry, ip, 0).w;
    // World size of one pixel at this distance.
    float pixel = z * 36. / lens[0].w / float(size.x);
    float reach = .0034 * 2.6;
    int taps = 9;
    float stepPx = max(1., reach / pixel / float(taps));
    vec3 sum = profile(0.) * centre.rgb;
    vec3 wsum = profile(0.);
    ivec2 dir = axis == 0 ? ivec2(1, 0) : ivec2(0, 1);
    for (int k = -taps; k <= taps; ++k) {
        if (k == 0) continue;
        ivec2 q = ip + dir * int(round(float(k) * stepPx));
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
        float x = float(k) * stepPx * pixel;
        vec3 w = profile(x * x);
        vec3 v = centre.rgb;
        if (isSkin(q)) {
            float zq = texelFetch(geometry, q, 0).w;
            float dz = abs(zq - z);
            if (dz < .006 + 2. * abs(x)) v = texelFetch(prev, q, 0).rgb;
        }
        sum += w * v;
        wsum += w;
    }
    vec3 blurred = sum / wsum;
    // Keep a share of the unblurred signal so the narrow structure survives.
    vec3 keep = strength * vec3(.88, .70, .52);
    imageStore(dest, ip, vec4(mix(centre.rgb, blurred, keep), centre.a));
}
