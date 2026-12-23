// SPDX-License-Identifier: MIT
// OIDN expects FLOAT3 inputs with explicit row and pixel strides. Retain
// linear-luma second moments in color.w for the same variance mix as CUDA.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 6) uniform sampler2D total;
layout(binding = 7) uniform sampler2D geometry;
layout(binding = 8) uniform sampler2D albedo;
layout(rgba16f, binding = 0) writeonly uniform image2D dest;
layout(r32ui, binding = 4) uniform uimage2D faults;
layout(std430, binding = 7) buffer Planes { vec4 px[]; };
layout(location = 0) uniform int stepId;
layout(location = 1) uniform int samples;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), size = imageSize(dest);
    if (any(greaterThanEqual(p, size))) return;
    int i = p.y * size.x + p.x, n = size.x * size.y;
    if (stepId == 0) {
        vec4 c = texelFetch(total, p, 0), a = texelFetch(albedo, p, 0);
        px[i] = vec4(max(vec3(0.), c.rgb / float(samples)), c.w);
        px[i+n] = texelFetch(geometry, p, 0);
        px[i+2*n] = vec4(min(vec3(1.), a.rgb * a.rgb), a.w);
        return;
    }
    vec4 c = px[i];
    vec3 result = px[i+3*n].rgb;
    if (any(isnan(result)) || any(isinf(result))) {
        imageAtomicAdd(faults, ivec2(0), 1u);
        result = c.rgb;
    }
    precise float y = c.r * .23 + c.g * .67 + c.b * .10;
    precise float variance = max(0., c.w / float(samples) - y * y);
    precise float blend = .0035 + .078 / (1. + variance / (.003 + .073 * y * y));
    precise vec3 radiance = result + (c.rgb - result) * blend;
    vec4 v = vec4(max(vec3(0.), radiance), 1.);
    imageStore(dest, p, vec4(unpackHalf2x16(packHalf2x16(v.xy)), unpackHalf2x16(packHalf2x16(v.zw))));
}
