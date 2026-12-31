// SPDX-License-Identifier: MIT
// Blurs two values per pixel within the field of that pixel, along one axis. Light never leaks from a
// sleeve onto the wall behind it. The blur follows the size of the thing, so a face far away keeps its
// shape and a face close up does not turn into a contour map.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform usampler2D source; // two values, field and scale
layout(rg32ui, binding = 0) writeonly uniform uimage2D dest;
layout(location = 0) uniform int vertical;
// Sum of the taps inside the field. Returns whether the field ended before the blur did.
bool gather(ivec2 p, ivec2 extent, uint field, float sigma, int stride, out vec2 sum, out float total) {
    int r = int(ceil(2.6 * sigma / float(stride)));
    ivec2 way = vertical == 1 ? ivec2(0, stride) : ivec2(stride, 0);
    bool cut = false;
    sum = vec2(0.);
    total = 0.;
    for (int j = -r; j <= r; ++j) {
        ivec2 q = p + way * j;
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, extent)))
            continue;
        uvec2 v = texelFetch(source, q, 0).rg;
        if (leadOf(v.y & 65535u) != field) {
            cut = true;
            continue;
        }
        float d = float(j * stride) / sigma, g = exp(-.5 * d * d);
        sum += g * unpackSnorm2x16(v.x);
        total += g;
    }
    return cut;
}
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = ivec2(size.xy);
    if (any(greaterThanEqual(p, extent)))
        return;
    uvec2 here = texelFetch(source, p, 0).rg;
    uint field = leadOf(here.y & 65535u);
    if (field == 0u) {
        imageStore(dest, p, uvec4(here, 0u, 0u));
        return;
    }
    float scale = unpackHalf2x16(here.y >> 16).x / size.w;
    float sigma = key.w * clamp(scale / 900., .22, 1.);
#ifdef PAINTED
    sigma *= trait[here.y & 65535u].feel.x;
#endif
    sigma = max(.8, sigma);
    // Taps closer than sigma / 2.5 add cost and no smoothness inside a field. Next to its border they
    // do: every other pixel would lose the same tap, and the border of the tone would turn into a comb.
#ifdef PAINTED
    const int stride = 1; // painted tones jump in the middle of a field too
#else
    int stride = max(1, int(sigma / 2.5));
#endif
    vec2 sum;
    float total;
    if (gather(p, extent, field, sigma, stride, sum, total) && stride > 1)
        gather(p, extent, field, sigma, 1, sum, total);
    imageStore(dest, p, uvec4(packSnorm2x16(sum / total), here.y, 0u, 0u));
}
