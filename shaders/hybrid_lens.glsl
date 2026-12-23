// SPDX-License-Identifier: MIT
// Five exact camera positions can turn one out-of-focus highlight into
// five distinct highlights. Use a smaller physical aperture in projection
// and integrate the remaining footprint in linear light before denoising.
layout(local_size_x=8,local_size_y=8) in;
layout(binding=6) uniform sampler2D total;
layout(binding=7) uniform sampler2D geometry;
layout(binding=8) uniform sampler2D material;
layout(rgba32f, binding=6) writeonly uniform image2D result;
// x: residual aperture scale. Used when the depth layers are off.
layout(location=0) uniform vec4 aperture;
#define scale aperture.x
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy), size = imageSize(result);
    if (any(greaterThanEqual(ip,size))) return;
    vec4 middle = texelFetch(total,ip,0);
    float radius = max(.69, scale * abs(texelFetch(material,ip,0).w));
    if (radius < .30) { imageStore(result, ip, middle); return; }
    float z = texelFetch(geometry,ip,0).w;
    vec2 uv = (vec2(ip)+.5) / vec2(size);
    float centre = clamp(1. / (radius*radius), .3, 4.);
    vec4 value = centre * middle;
    float weight = centre;
    vec2 delta = vec2(.89,.4559605);
    int taps = radius < 1.5 ? 8 : radius < 3.5 ? 16 : 32;
    vec2 footprint = vec2(1.,.8) * min(radius, 28.) / vec2(size);
    for (int i=0; i<taps; ++i) {
        float a = sqrt((float(i)+.5) / float(taps));
        vec2 p = uv + delta * (a * footprint);
        vec2 integral = p * vec2(size);
        ivec2 other = clamp(ivec2(integral), ivec2(0), size-1);
        float otherZ = texelFetch(geometry,other,0).w;
        float otherBlur = scale * abs(texelFetch(material,other,0).w);
        // Don't wash a sharp foreground silhouette into the far layer.
        float w = smoothstep(-.45, .55, otherBlur - a * radius + .37);
        if (otherZ < z * .962)
            w *= smoothstep(.18, .90, otherBlur / max(.3,radius));
        value += textureLod(total, p, 0.) * w;
        weight += w;
        delta = mat2(-.737368879,.675490294,-.675490294,-.737368879) * delta;
    }
    imageStore(result,ip,mix(middle,value / weight,smoothstep(.30,.85,radius)));
}
