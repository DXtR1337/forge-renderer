layout(local_size_x = 8, local_size_y = 8) in;
layout(location = 0) uniform int pass;
layout(location = 1) uniform int samples;
// 1: out of focus the sharp albedo guide lets go. 0: the guide always holds.
layout(location = 2) uniform float loose;
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(binding = 6) uniform sampler2D total;
layout(binding = 7) uniform sampler2D geometry;
layout(binding = 8) uniform sampler2D albedo;
layout(binding = 12) uniform sampler2D prev;
float Y(vec3 c) {
    return dot(c, vec3(.23, .67, .10));
}
float sq(float a) {
    return a * a;
}
void main() {
    ivec2 ij = ivec2(gl_GlobalInvocationID.xy), sz = imageSize(dest);
    if (any(greaterThanEqual(ij, sz)))
        return;
    vec4 normal = texelFetch(geometry, ij, 0);
    vec4 guide = texelFetch(albedo, ij, 0);
    // The guide comes from the central, sharp camera sample. Out of focus
    // it must not put sharp texture back onto the blurred image.
    guide.rgb = mix(guide.rgb, vec3(1.), loose * smoothstep(1.5, 5., abs(guide.w)));
    if (pass == 0) {
        vec4 x = texelFetch(total, ij, 0) / float(samples);
#ifdef RAW_ONLY
        imageStore(dest, ij, vec4(x.rgb, 1.));
        return;
#endif
        float var = max(0., x.a - sq(Y(x.rgb))) / float(samples);
        x = vec4(x.rgb / guide.rgb, sqrt(var) / Y(guide.rgb));
        imageStore(dest, ij, x);
        return;
    }
    vec4 c = texelFetch(prev, ij, 0);
    float l = Y(c.rgb);
    float amp = .016 + .045 * l + c.a * 1.54;
    int stepSize = 1 << (pass - 1);
    vec4 s = c * 1.25;
    float w = 1.25;
    // Under a blurred picture the sharp depth map would only cut seams into it.
    float defocus = smoothstep(.75, 4., abs(guide.w));
    for (int j = -1; j <= 1; j++)
        for (int i = -1; i <= 1; i++) {
            if (i == 0 && j == 0)
                continue;
            ivec2 q = clamp(ij + ivec2(i, j) * stepSize, ivec2(0), sz - 1);
            vec4 a = texelFetch(prev, q, 0);
            vec4 b = texelFetch(geometry, q, 0);
            float dist = abs(b.w - normal.w) / (.0005 + .006 * float(stepSize) * normal.w);
            float ang = normal.w >= 511. || b.w >= 511. ? 0. : 1. - clamp(dot(normal.xyz, b.xyz), 0., 1.);
            float value = abs(Y(a.rgb) - l) / max(.0002, amp + 1.24 * a.w);
            float wt = exp2(-(min(24., dist) + ang * 24.) * (1. - defocus * mix(.92, 1., loose)) -
                            value * (.83 + .24 * float(pass))) *
                       ((i * j == 0) ? .78 : .49);
            s += wt * a;
            w += wt;
        }
    float base = pass == 1 ? .94 : pass == 2 ? .82 : pass == 3 ? .64 : .42;
    float strength = clamp((c.a + .024) / (l * .185 + .044) + defocus * .75, .25, 1.);
    vec4 avg = s / w;
    avg.rgb = mix(c.rgb, avg.rgb, base * strength);
    avg.a *= .69;
    if (pass == 4)
        avg.rgb *= guide.rgb;
    imageStore(dest, ij, avg);
}
