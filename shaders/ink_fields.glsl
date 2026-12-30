// SPDX-License-Identifier: MIT
// The four strongest fields around each pixel with their blurred coverage. The border between two fields
// lies where their coverage is equal, which is a smooth curve even where the samples make a staircase.
// Lists keep the cost independent of the number of fields. One pass goes along rows, one along columns.
layout(local_size_x = 8, local_size_y = 8) in;
#ifdef ACROSS
layout(binding = 0) uniform usampler2D fields;
layout(binding = 1) uniform sampler2D pressed; // how present the strokes are, in a steady shot
#else
layout(binding = 0) uniform usampler2D ids;
layout(binding = 1) uniform sampler2D weights;
layout(binding = 2) uniform sampler2D steps;
layout(std430, binding = 3) readonly buffer Inks { Ink ink[]; };
#endif
layout(rgba16ui, binding = 0) writeonly uniform uimage2D idsOut;
layout(rgba16f, binding = 1) writeonly uniform image2D weightsOut;
layout(r16f, binding = 2) writeonly uniform image2D stepsOut;
const int ROOM = 8;
uint id[ROOM];
float weight[ROOM];
int used = 0;
void add(uint f, float w) {
    for (int i = 0; i < used; ++i)
        if (id[i] == f) {
            weight[i] += w;
            return;
        }
    if (used < ROOM) {
        id[used] = f;
        weight[used++] = w;
    }
}
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = ivec2(size.xy);
    if (any(greaterThanEqual(p, extent)))
        return;
    const float sigma = up.w, fine = max(1.05, .8 * size.w);
    const int r = int(ceil(3. * max(sigma, fine)));
    float total = 0., line = 0., lineTotal = 0.;
    // From the middle outwards: when the list is full, the field of this very pixel is in it.
    for (int i = 0; i <= 2 * r; ++i) {
        int j = (i & 1) == 1 ? (i + 1) / 2 : -i / 2;
        float g = exp(-.5 * float(j * j) / (sigma * sigma)), h = exp(-.5 * float(j * j) / (fine * fine));
        total += g;
        lineTotal += h;
#ifdef ACROSS
        uvec4 f = texelFetch(fields, clamp(p + ivec2(j, 0), ivec2(0), extent - 1), 0);
        uvec4 jump = f >> 15;
        // One line of samples covers half a pixel. The factor two makes its height one before the blur.
        float marks = float(jump.x + jump.y + jump.z + jump.w) * .5;
        if (marks > 0. && zenith.w > .5)
            marks *= texelFetch(pressed, clamp(p + ivec2(j, 0), ivec2(0), extent - 1), 0).r;
        line += h * marks;
        f &= 32767u;
        if (f.x == f.y && f.x == f.z && f.x == f.w)
            add(f.x, g);
        else
            for (int k = 0; k < 4; ++k)
                add(f[k], g * .25);
#else
        ivec2 q = clamp(p + ivec2(0, j), ivec2(0), extent - 1);
        uvec4 f = texelFetch(ids, q, 0);
        vec4 w = texelFetch(weights, q, 0);
        line += h * texelFetch(steps, q, 0).r;
        for (int k = 0; k < 4 && w[k] > 0.; ++k)
            add(f[k], g * w[k]);
#endif
    }
#ifndef ACROSS
    // The blur that makes borders smooth would also swallow a string or the tip of a leaf.
    // Scenery without strokes holds only among its own kind, or a leaf would dent the outline before it.
    total = 0.;
    bool outlined = false;
    for (int i = 0; i < used; ++i)
        outlined = outlined || ink[id[i]].light.w > 0.;
    for (int i = 0; i < used; ++i) {
        if (!outlined || ink[id[i]].light.w != 0.)
            weight[i] *= 1. + ink[id[i]].more.z * max(1., 1. / size.w); // below 1080 lines the blur stays, things shrink
        total += weight[i];
    }
#endif
    uvec4 best = uvec4(0u);
    vec4 most = vec4(0.);
    for (int k = 0; k < 4; ++k) {
        int at = -1;
        for (int i = 0; i < used; ++i)
            // An equal weight goes to the lower number, so the order of arrival never shows.
            if (weight[i] > 0. && (at < 0 || weight[i] > weight[at] || (weight[i] == weight[at] && id[i] < id[at])))
                at = i;
        if (at < 0)
            break;
        best[k] = id[at];
        most[k] = weight[at] / total;
        weight[at] = 0.;
    }
    line /= lineTotal;
#ifndef ACROSS
    line = min(1., line * fine * 2.5066); // back to height one on the line
#endif
    imageStore(idsOut, p, best);
    imageStore(weightsOut, p, most);
    imageStore(stepsOut, p, vec4(line));
}
