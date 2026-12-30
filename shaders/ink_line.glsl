// SPDX-License-Identifier: MIT
// Paints the drawing. Every pixel takes four samples. A sample knows the two strongest fields around it:
// the first gives its paint, their border gives the stroke.
layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, binding = 3) readonly buffer Inks { Ink ink[]; };
layout(binding = 0) uniform usampler2D ids;
layout(binding = 1) uniform sampler2D weights;
layout(binding = 2) uniform sampler2D steps;
layout(binding = 3) uniform usampler2D smoothTone; // blurred tone and rim
layout(binding = 4) uniform usampler2D sides;      // light and deep shade as signed fields
#ifdef PAINTED
layout(std430, binding = 4) readonly buffer Lamps { Lamp lamp[]; };
layout(std430, binding = 5) readonly buffer Pairs { float pair[]; }; // 64 by 64 for each figure
layout(std430, binding = 6) readonly buffer Press { vec2 nodes; float node[]; };
layout(binding = 5) uniform usampler2D painted;
layout(binding = 6) uniform sampler2D behind; // the set, and the part of it before the figures
layout(binding = 7) uniform sampler2D before;
layout(binding = 8) uniform sampler2D seen;    // twice as fine as the picture, like the next one
layout(location = 0) uniform int cutout;       // 1 a drawing for a layer: no set, and its cover in alpha
layout(binding = 9) uniform usampler2D heads;  // 1 the head, 2 the front of the face, 4 skin
#endif
layout(rgba16f, binding = 0) writeonly uniform image2D drawn;
ivec2 extent;
#ifdef PAINTED
const float COVER = .92; // how much of the paint a stroke hides
#else
const float COVER = .94;
#endif

struct Near { vec2 side, tone; float scale; };
// A value of one field at any point, from the pixels that show this field.
Near read(uint field, vec2 p) {
    field = leadOf(field);
    ivec2 i = ivec2(floor(p));
    vec2 f = p - vec2(i);
    Near r = Near(vec2(0.), vec2(0.), 0.);
    float total = 0.;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1), q = clamp(i + o, ivec2(0), extent - 1);
        uvec2 a = texelFetch(sides, q, 0).rg;
        if (leadOf(a.y & 65535u) != field)
            continue;
        float w = (o.x == 1 ? f.x : 1. - f.x) * (o.y == 1 ? f.y : 1. - f.y) + 1e-5;
        r.side += w * unpackSnorm2x16(a.x);
        r.tone += w * unpackSnorm2x16(texelFetch(smoothTone, q, 0).r);
        r.scale += w * unpackHalf2x16(a.y >> 16).x;
        total += w;
    }
    if (total == 0.) {
        // A pixel or two outside: a corner cut by the blur. Take the closest ones.
        for (int y = -2; y <= 3; ++y)
            for (int x = -2; x <= 3; ++x) {
                ivec2 q = clamp(i + ivec2(x, y), ivec2(0), extent - 1);
                uvec2 a = texelFetch(sides, q, 0).rg;
                if (leadOf(a.y & 65535u) != field)
                    continue;
                vec2 d = vec2(q) - p;
                float w = exp(-1.5 * dot(d, d)) + 1e-9;
                r.side += w * unpackSnorm2x16(a.x);
                r.tone += w * unpackSnorm2x16(texelFetch(smoothTone, q, 0).r);
                r.scale += w * unpackHalf2x16(a.y >> 16).x;
                total += w;
            }
    }
    if (total == 0.)
        return Near(vec2(1.), vec2(1., 0.), 0.);
    r.side /= total;
    r.tone /= total;
    r.scale /= total;
    return r;
}
// How much of the moving mesh covers a point, or in a record the figure this field belongs to.
float cast_(vec2 p, uint field) {
    ivec2 i = ivec2(floor(p));
    vec2 f = p - vec2(i);
    float sum = 0.;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1), q = clamp(i + o, ivec2(0), extent - 1);
        uvec4 a = texelFetch(ids, q, 0);
        vec4 w = texelFetch(weights, q, 0);
        float part = 0.;
        for (int j = 0; j < 4; ++j)
#ifdef PAINTED
            part += w[j] * float(trait[a[j]].kin.z == trait[field].kin.z);
#else
            part += w[j] * ink[a[j]].line.w;
#endif
        sum += part * (o.x == 1 ? f.x : 1. - f.x) * (o.y == 1 ? f.y : 1. - f.y);
    }
    return sum;
}
#ifdef PAINTED
// The same for the head alone. Nose, lips and chin stand out against the collar and the chest of their own
// figure, so there a rim of light needs less than the end of the figure. What lies close behind the head, as it
// is on average within three centimetres, still counts.
float headCover(vec2 p, uint field, float scale) {
    vec2 at = 2. * p + .5;
    ivec2 i = ivec2(floor(at + .5)), last = 2 * extent - 1;
    float sum = 0., total = 0., reach = 0., wide = max(6., .06 * scale) * .6;
    for (int y = -3; y <= 3; ++y)
        for (int x = -3; x <= 3; ++x) {
            ivec2 q = clamp(ivec2(floor(at + vec2(x, y) * wide + .5)), ivec2(0), last);
            if ((texelFetch(heads, q, 0).r & 1u) == 0u)
                continue;
            float w = exp(-.18 * float(x * x + y * y));
            reach += w / texelFetch(seen, q, 0).g;
            total += w;
        }
    reach = total > 0. ? reach / total + trait[field].edge.y : 0.;
    total = 0.;
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x) {
            ivec2 q = clamp(i + ivec2(x, y), ivec2(0), last);
            vec2 d = (vec2(q) - at) / (2. * up.w);
            float w = exp(-.5 * dot(d, d));
            total += w;
            vec2 s = texelFetch(seen, q, 0).rg;
            uint other = texelFetch(painted, q, 0).r & 32767u;
            if (s.x > 0. && trait[other].kin.z == trait[field].kin.z &&
                ((texelFetch(heads, q, 0).r & 5u) > 0u || s.y * reach > 1.))
                sum += w;
        }
    return sum / total;
}
#endif
vec4 sky(vec2 p) {
#ifdef PAINTED
    return cutout == 1 ? vec4(0.) : vec4(textureLod(behind, (p + .5) / size.xy, 0.).rgb, 1.);
#endif
    vec3 d = ahead.xyz + right.xyz * ((p.x + .5 - .5 * size.x) / eye.w) + up.xyz * ((.5 * size.y - p.y - .5) / eye.w);
    float h = clamp(d.z / length(d) * 1.9 + .08, 0., 1.);
    return vec4(mix(horizon.rgb, zenith.rgb, h * (2. - h)), 1.);
}
vec4 paint(uint field, vec2 p, vec2 pixel, float noise, Near n) {
    if (field == 0u)
        return sky(pixel);
    Ink c = ink[field];
    vec3 color = c.light.rgb * mix(vec3(1.), keyColor.rgb, c.more.w);
    float depth = eye.w / max(n.scale, 1e-3);
    if (c.more.y < .5) {
        vec2 cover = step(0., n.side);
        // The slope is only needed close to the border of a tone.
        if (min(abs(n.side.x), abs(n.side.y)) < .97) {
            vec2 dx = read(field, p + vec2(1., 0.)).side - read(field, p - vec2(1., 0.)).side;
            vec2 dy = read(field, p + vec2(0., 1.)).side - read(field, p - vec2(0., 1.)).side;
            vec2 slope = .5 * sqrt(dx * dx + dy * dy);
#ifdef PAINTED
            cover = vec2(toneCover(n.side.x + .02 * noise, slope.x), toneCover(n.side.y, slope.y));
#else
            cover = vec2(toneCover(n.side.x, slope.x), toneCover(n.side.y, slope.y));
#endif
        }
        color = toneColor(color, c.shade.rgb, c.deep.rgb, cover.x, cover.y);
#ifdef PAINTED
        Lamp own = lamp[trait[field].kin.y];
        vec4 side = own.rim;
        vec3 edge = own.color.rgb;
        float wide = clamp(sqrt(n.scale / size.w / 800.), .42, 1.15);
#else
        vec4 side = rim;
        vec3 edge = rimColor.rgb;
        float wide = inkSize(n.scale / size.w);
#endif
        if (c.more.x > 0. && side.w > 0. && c.line.w > .5) {
            float w = rimWidth(side.w * c.more.x * wide, n.tone.y, noise);
            vec2 way = vec2(dot(side.xyz, right.xyz), -dot(side.xyz, up.xyz));
            float l = length(way);
            if (w > .4 && l > .05) {
                float q = cast_(p + way / l * w, field);
#ifdef PAINTED
                ivec2 own_ = 2 * clamp(ivec2(floor(p + .5)), ivec2(0), extent - 1);
                if (trait[field].edge.y > 0. && (texelFetch(heads, own_, 0).r & 2u) > 0u)
                    q = min(q, headCover(p + way / l * w, field, n.scale));
#endif
                color = mix(color, edge, rimCover(q, up.w));
            }
        }
    }
    return vec4(mix(color, mist.rgb, mistAmount(depth, mist.w, 0.)), 1.);
}
#ifdef PAINTED
// How hard the pen presses here, -1 to 1: normal numbers on a coarse grid with a cubic between them.
// It decides where a stroke swells and where it fades, so it is the noise of the record, not one of our own.
float press(vec2 p) {
    vec2 at = (p + .5) * nodes / size.xy - .5, f = fract(at), g = 1. - f;
    ivec2 i = ivec2(floor(at)), last = ivec2(nodes) - 1;
    vec2 w[4];
    w[0] = -.75 * f * g * g;
    w[1] = (1.25 * f - 2.25) * f * f + 1.;
    w[2] = (1.25 * g - 2.25) * g * g + 1.;
    w[3] = 1. - w[0] - w[1] - w[2];
    float sum = 0.;
    for (int k = 0; k < 16; ++k) {
        ivec2 n = clamp(i + ivec2(k & 3, k >> 2) - 1, ivec2(0), last);
        sum += w[k & 3].x * w[k >> 2].y * node[n.y * (last.x + 1) + n.x];
    }
    return clamp(sum / 1.6, -1., 1.);
}
// Strokes somebody painted on the body, for one of the four samples of a pixel.
float fixedStroke(ivec2 pixel, int s) {
    return float(texelFetch(painted, 2 * pixel + ivec2(s & 1, s >> 1), 0).r >> 24) / 255.;
}
#endif
void main() {
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    extent = ivec2(size.xy);
    if (any(greaterThanEqual(pixel, extent)))
        return;
    uvec4 f = texelFetch(ids, pixel, 0);
    vec4 w = texelFetch(weights, pixel, 0);
    vec4 color = vec4(0.);
#ifdef PAINTED
    float noise = mapSpan.z * press(vec2(pixel));
    vec4 veil = cutout == 1 ? vec4(0.) : texelFetch(before, pixel, 0);
    bool plain = fixedStroke(pixel, 0) + fixedStroke(pixel, 1) + fixedStroke(pixel, 2) + fixedStroke(pixel, 3) == 0.;
#else
    float noise = mapSpan.z * inkNoise(vec2(pixel) / (46. * size.w), int(ahead.w));
    const vec4 veil = vec4(0.);
    const bool plain = true;
#endif
    // The noise takes a stroke down to nothing, unless the record sets a floor. A step in depth is a blurred
    // line and needs a higher one, .8, to be there in every drawing.
    float thin = horizon.w > 0. ? (horizon.w - 1.) / 1.1 : -9.;
    if (plain && w.x > .9999 && texelFetch(steps, pixel, 0).r < .02) {
        color = paint(f.x, vec2(pixel), vec2(pixel), noise, f.x == 0u ? Near(vec2(1.), vec2(1.), 0.) : read(f.x, vec2(pixel)));
        imageStore(drawn, pixel, vec4(color.rgb * (1. - veil.a) + veil.rgb, color.a));
        return;
    }
    for (int s = 0; s < 4; ++s) {
        vec2 at = vec2(pixel) + (vec2(s & 1, s >> 1) - .5) * .5;
        ivec2 i = ivec2(floor(at));
        vec2 t = at - vec2(i);
        uint id[8];
        float sum[8];
        int used = 0;
        float jump = 0.;
        for (int k = 0; k < 4; ++k) {
            ivec2 o = ivec2(k & 1, k >> 1), q = clamp(i + o, ivec2(0), extent - 1);
            float part = (o.x == 1 ? t.x : 1. - t.x) * (o.y == 1 ? t.y : 1. - t.y);
            uvec4 a = texelFetch(ids, q, 0);
            vec4 b = texelFetch(weights, q, 0) * part;
            jump += part * texelFetch(steps, q, 0).r;
            for (int j = 0; j < 4 && b[j] > 0.; ++j) {
                int at_ = 0;
                while (at_ < used && id[at_] != a[j])
                    ++at_;
                if (at_ == used) {
                    if (used == 8)
                        continue;
                    id[used] = a[j];
                    sum[used++] = 0.;
                }
                sum[at_] += b[j];
            }
        }
        int first = 0, second = -1;
        for (int k = 1; k < used; ++k)
            if (sum[k] > sum[first] || (sum[k] == sum[first] && id[k] < id[first]))
                first = k;
        for (int k = 0; k < used; ++k)
            if (k != first && (second < 0 || sum[k] > sum[second] || (sum[k] == sum[second] && id[k] < id[second])))
                second = k;
        uint a = id[first], b = second < 0 ? a : id[second];
        Near n = a == 0u ? Near(vec2(1.), vec2(1.), 0.) : read(a, at);
        vec4 c = paint(a, at, at, noise, n);
        float stroke = 0.;
        Ink A = ink[a], B = ink[b];
        float size1 = n.scale > 0. ? inkSize(n.scale / size.w) : 0.;
        if (a != b && sum[first] - sum[second] < .98) {
            Near m = b == 0u ? Near(vec2(1.), vec2(1.), 0.) : read(b, at);
            float size2 = m.scale > 0. ? inkSize(m.scale / size.w) : 0., apart = borderDistance(sum[first], sum[second], up.w);
            // A thing with strokes keeps its outline before a set without them. Below zero nothing is
            // drawn on either side: a blush on a cheek, the string before a coat.
            // Between the moving mesh and the set the stroke is full, inside either of them lighter.
            float weight = min(A.light.w, B.light.w) < 0. ? 0. : max(A.light.w, B.light.w);
#ifdef PAINTED
            // Against the set a small figure keeps a pen that is wide enough to part it from there.
            if (a == 0u || b == 0u)
                size2 = max(size2, .7);
            uvec4 p = trait[a].kin, q = trait[b].kin;
            if (a != 0u && b != 0u)
                weight = p.z > 0u && p.z == q.z ? pair[(p.z - 1u) * 4096u + p.w * 64u + q.w] : 1.;
#else
            if (min(A.light.w, B.light.w) > 0. && A.line.w == B.line.w)
                weight = .62 * min(A.light.w, B.light.w);
#endif
            stroke = strokeCover(strokeHalf(right.w, weight, max(size1, size2), max(noise, thin)), apart);
            // Where no stroke hides the border, choosing one side per sample would move an upright edge in
            // steps of half a pixel. A ramp as wide as the distance between the samples moves it evenly.
            if (apart < .25)
                c = mix(paint(b, at, at, noise, m), c, .5 + 2. * apart);
        }
        if (a != 0u && A.light.w > 0.)
            stroke = max(stroke, strokeStep(jump, max(1.05, .8 * size.w), right.w * min(1., A.light.w), size1,
                                            zenith.w > .5 ? max(noise, -.18) : noise));
        if (stroke > 0.) {
            // The darker of the two inks draws the border. The sky has none.
            uint owner = A.light.w <= 0. ? b : B.light.w <= 0. ? a : dot(B.line.rgb, vec3(1.)) < dot(A.line.rgb, vec3(1.)) ? b : a;
            float depth = eye.w / max(owner == a ? n.scale : read(b, at).scale, 1e-3);
            c = mix(c, vec4(mix(ink[owner].line.rgb, mist.rgb, mistAmount(depth, mist.w, 0.)), 1.), stroke * COVER);
        }
#ifdef PAINTED
        if (a != 0u)
            c = mix(c, vec4(A.line.rgb, 1.), fixedStroke(pixel, s));
#endif
        color += .25 * c;
    }
    imageStore(drawn, pixel, vec4(color.rgb * (1. - veil.a) + veil.rgb, color.a));
}
