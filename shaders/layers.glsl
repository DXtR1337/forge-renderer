// SPDX-License-Identifier: MIT
// Depth of field in four layers. Every shutter phase looks through its own
// point of the pupil and files its pixel as top, near, sharp or far, with the
// radius of its own circle. The phases cover part of the aperture; this pass
// spreads the rest and stacks the result: far, sharp, near, top.
// The near layer is scattered with coverage, so a defocused edge in front
// melts over a sharp set, and a thin bright line fades as it widens.
// The top layer is a second near one, for what crosses a near thing.
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 6) uniform sampler2D total;
layout(binding = 7) uniform sampler2D geometry;
layout(binding = 8) uniform sampler2D albedoOld;
layout(binding = 18) uniform sampler2D nearSum; // premultiplied, a: phases
layout(binding = 19) uniform sampler2D farSum;
layout(binding = 20) uniform sampler2D spread;  // radius times phases: near, far, top
layout(binding = 21) uniform sampler2D reachMap;
layout(binding = 24) uniform sampler2D topSum;
layout(rgba32f, binding = 6) writeonly uniform image2D result;
layout(rgba16f, binding = 1) uniform image2D depthGuide;
layout(rgba16f, binding = 2) writeonly uniform image2D albedoGuide;
layout(r8, binding = 3) writeonly uniform image2D cover;
// x: residual aperture scale, y: unused, z: cat eye, w: brighter core.
layout(location = 0) uniform vec4 aperture;
layout(location = 1) uniform float phases;
float Y(vec3 c) { return dot(c, vec3(.23, .67, .10)); }

// Under three rings a circle gets too few taps and leaves copies of its edge:
// those circles have a small disc of their own, see main().
float coarse(float r, float ring) { return smoothstep(2., 3.5, r / ring); }
float ringWeight(int j, float x) {
    // Share of ring j in a disc x rings wide. The shares add up to one for
    // any x, so a solid layer stays solid whatever its circle.
    float m = floor(x), f = x - m;
    return (2. * float(j) + 1.) * min(1., x - float(j)) / (m * m + (2. * m + 1.) * f);
}
bool clipped(vec2 d, int j, float x, vec2 shift) {
    vec2 e = d * (float(j) + .5) / x - shift;
    return dot(e, e) > 1.;
}
// What the cat eye leaves of a disc x rings wide.
float kept(int rings, float x, vec2 shift) {
    float full = 0.;
    for (int j = 0; j < rings && float(j) < x; ++j) {
        float angle = 2.39996323 * float(j), w = ringWeight(j, x) * (j == 0 ? 1. : .5);
        vec2 d = vec2(cos(angle), sin(angle));
        if (!clipped(-d, j, x, shift)) full += w;
        if (j > 0 && !clipped(d, j, x, shift)) full += w;
    }
    return max(full, .2);
}
// Rings of opposite pairs: the centroid never moves. Each tap reads the mip
// level that covers its share of the disc, so a wide circle stays smooth. The
// pattern is the same for every pixel: a plain convolution, without grain.
vec4 disc(sampler2D sum, int channel, vec2 uv, vec2 size, float R, float own, vec2 shift, float over, float split, out vec4 above, out float mean, out vec2 wide) {
    int rings = R < 4. ? 4 : R < 12. ? 8 : R < 40. ? 14 : 22;
    float n = float(rings);
    bool cut = dot(shift, shift) > 1e-4;
    vec4 acc = vec4(0.);
    above = vec4(0.);
    mean = 0.;
    wide = vec2(0.); // coverage by circles too wide for a guide, and their blur
    for (int j = 0; j < rings; ++j) {
        float a = j == 0 ? 0. : (float(j) + .5) / n, angle = 2.39996323 * float(j);
        float lod = max(0., log2(R * sqrt(3.14159 * (float(j) + .5)) / n) - .15);
        vec2 d = vec2(cos(angle), sin(angle));
        for (int side = 0; side < (j == 0 ? 1 : 2); ++side) {
            d = -d;
            vec2 p = uv + d * a * R * vec2(1., .8) / size;
            vec4 v = textureLod(sum, p, lod);
            if (v.a < 1e-4) continue;
            float r = max(.35, aperture.x * textureLod(spread, p, lod)[channel] / v.a);
            // Behind the focus a wider circle lies further back: the nearer
            // surface at this pixel hides what would spread over it.
            if (own > 0.) r = min(r, own);
            float x = r / R * n;
            if (x <= float(j) || (cut && clipped(d, j, x, shift))) continue;
            float e = (float(j) + .5) / x;
            float part = split > 0. ? coarse(r, split) : split < 0. ? 1. - coarse(r, -split) : 1.;
            if (part <= 0.) continue;
            float k = part * ringWeight(j, x) * (j == 0 ? 1. : .5) * (1. + aperture.w * (.55 - e * e)) / (1. + .05 * aperture.w);
            if (over > 0. && r > .5 * over) { // one surface with the top layer
                above += k * v;
                continue;
            }
            // Hidden in some phases by the top layer, it is still there.
            if (over > 0.) v *= phases / max(phases - textureLod(topSum, p, lod).a, .25 * phases);
            acc += k * v;
            mean += k * v.a * r;
            float coc = r / aperture.x;
            wide += k * v.a * vec2(smoothstep(1.5, 5., coc), min(coc, 6.));
        }
    }
    mean /= max(acc.a, 1e-6);
    if (cut && acc.a > 0. && own <= 0.) {
        float full = kept(rings, max(.05, mean / R * n), shift);
        acc /= full;
        wide /= full;
    }
    if (cut && above.a > 0.) above /= kept(rings, max(.05, over / R * n), shift);
    return acc;
}
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy), isize = imageSize(result);
    if (any(greaterThanEqual(ip, isize))) return;
    vec2 size = vec2(isize), uv = (vec2(ip) + .5) / size;
    vec4 t = texelFetch(total, ip, 0), n0 = texelFetch(nearSum, ip, 0), b0 = texelFetch(farSum, ip, 0);
    vec2 s0 = texelFetch(spread, ip, 0).xy;
    vec2 reached = textureLod(reachMap, uv, 0.).xy;
    float R = reached.y > .2 ? max(reached.x, reached.y) : reached.x;
    vec2 q = (uv - .5) * vec2(1., size.y / size.x);
    float edge = length(q) * 2.;
    vec2 shift = edge > 1e-4 ? normalize(q) * aperture.z * smoothstep(.25, 1.1, edge) * .75 : vec2(0.);
    // Interleaved gradient noise: fixed in the frame, no temporal crawl.
    float spin = 6.2831853 * fract(52.9829189 * fract(dot(vec2(ip), vec2(.06711056, .00583715))));
    vec4 near = vec4(0.);
    float nearR = 0., farR = 0.;
    vec2 wideNear = vec2(0.), unusedWide;
    // Both near layers use one R, hence the same mip levels, tap by tap.
    vec4 top = vec4(0.), above, w0 = texelFetch(topSum, ip, 0);
    float topR = 0.;
    if (reached.y > .2) top = disc(topSum, 2, uv, size, max(R, 1.), 0., shift, 0., 0., above, topR, unusedWide) / phases;
    if (R > .2) {
        float ring = R / (R < 12. ? 8. : R < 40. ? 14. : 22.);
        bool two = R > 6.;
        near = disc(nearSum, 0, uv, size, max(R, 1.), 0., shift, topR, two ? ring : 0., above, nearR, wideNear) / phases;
        top += above / phases;
        if (two) {
            float fineR;
            vec2 wideFine;
            vec4 fine = disc(nearSum, 0, uv, size, 3.5 * ring, 0., shift, topR, -ring, above, fineR, wideFine) / phases;
            top += above / phases;
            nearR = (nearR * near.a + fineR * fine.a) / max(near.a + fine.a, 1e-6);
            near += fine;
            wideNear += wideFine;
        }
        wideNear /= phases * max(near.a, 1.);
        near /= max(near.a, 1.);
        near.a = near.a > .996 ? 1. : near.a;
    }
    top /= max(top.a, 1.);
    // What is in focus gets half a pixel of softness, as the old lens gave it.
    vec4 tm = vec4(0.), sm = vec4(0.);
    for (int i = 0; i < 4; ++i) {
        vec2 o = i < 2 ? vec2(.5, .22) : vec2(-.22, .5), p = uv + (i % 2 == 0 ? o : -o) / size;
        vec4 ti = textureLod(total, p, 0.), k = textureLod(nearSum, p, 0.) + textureLod(farSum, p, 0.) + textureLod(topSum, p, 0.);
        tm += .25 * ti;
        sm += .25 * vec4(ti.rgb - k.rgb, phases - k.a);
    }
    float wb = b0.a / phases, wf = max(0., sm.a) / phases;
    vec3 sharp = max(sm.rgb, vec3(0.)) / phases, behind = sharp;
    if (wb > 1e-3) {
        farR = s0.y / b0.a;
        float own = max(.35, farR * aperture.x), unused;
        vec4 b = disc(farSum, 1, uv, size, max(own, 1.), own, shift, 0., 0., above, unused, unusedWide);
        behind += wb * (b.a > 1e-4 ? b.rgb / b.a : b0.rgb / b0.a);
    }
    float seen = wf + wb;
    vec4 g = texelFetch(albedoOld, ip, 0);
    bool marked = abs(g.w) >= 2047.;
    behind /= max(seen, 1e-4);
    if ((seen < .3 || marked) && near.a < 1.) {
        // Little or nothing was seen past the near layer: borrow from around it,
        // or from the layer itself. The difference of sums is only rounding there.
        // Whatever has a much smaller circle than this pixel also lies behind it.
        vec4 fill = vec4(0.), tint = vec4(0.);
        float tintBlur = 0., zs = 0., zw = 0., wide = s0.x / max(n0.a, 1e-3);
        for (int i = 0; i < 20; ++i) {
            float a = (float(i) + .5) / 20., angle = 2.39996323 * float(i) + spin;
            ivec2 o = clamp(ivec2(vec2(ip) + .5 + vec2(cos(angle), sin(angle)) * a * max(R, 4.) * vec2(1.25, 1.)), ivec2(0), isize - 1);
            vec4 no = texelFetch(nearSum, o, 0), wo = texelFetch(topSum, o, 0);
            float under = no.a > 1e-3 ? max(0., 1. - 3. * texelFetch(spread, o, 0).x / (no.a * wide)) : 0.;
            float open = max(0., phases - no.a - wo.a), w = (1.15 - a) * open;
            if (open < .02 * phases) open = 0.;
            fill += (1.15 - a) * (vec4(open > 0. ? max(texelFetch(total, o, 0).rgb - no.rgb - wo.rgb, vec3(0.)) : vec3(0.), open) + under * no);
            vec4 ao = texelFetch(albedoOld, o, 0);
            // The guide of a neighbour, as far as its own circle lets it speak.
            // Seen by no phase, it is a near thing itself: in this layer or, under
            // something wider, already in the one below.
            float ro = abs(ao.w), say = (1.15 - a) * open;
            if (ro >= 2047.) {
                float fo = texelFetch(farSum, o, 0).a;
                vec2 so = texelFetch(spread, o, 0).xy;
                say += (1.15 - a) * under * no.a;
                ro = fo > no.a ? so.y / fo : so.x / max(no.a, 1e-3);
            }
            tint += say * vec4(mix(ao.rgb, vec3(1.), smoothstep(1.5, 5., ro)), 1.);
            tintBlur += say * min(ro, 6.);
            if (w <= 0.) continue;
            if (no.a < .45 * phases) { zs += w * texelFetch(geometry, o, 0).w; zw += w; }
        }
        vec3 guess = fill.a > .01 * phases ? fill.rgb / fill.a : near.a > .5 ? near.rgb / near.a : max(vec3(0.), t.rgb - w0.rgb) / phases;
        behind = mix(guess, behind, smoothstep(.03, .3, seen));
        if (marked) g = mix(tint.a > 1e-3 ? vec4(tint.rgb, tintBlur) / tint.a : vec4(1., 1., 1., 6.), vec4(g.rgb, sign(g.w)), smoothstep(.4, .9, near.a));
        if (marked && zw > 0. && n0.a > .5 * phases) imageStore(depthGuide, ip, vec4(imageLoad(depthGuide, ip).xyz, zs / zw));
    }
    vec3 base = (1. - top.a) * (near.rgb + (1. - near.a) * behind), c = base + top.rgb;
    // A spread layer averages the noise of its phases, a sharp one keeps it.
    float v0 = max(0., tm.a / phases - Y(tm.rgb / phases) * Y(tm.rgb / phases)) * pow(clamp(1. - Y(w0.rgb) / max(1e-6, Y(t.rgb)), 0., 1.), 2.), nearCoc = nearR / aperture.x;
    float y = Y(c), keep = (1. - near.a) * (wf + wb / (1. + .4 * farR * farR)) / max(seen, 1e-4) + near.a / (1. + .4 * nearCoc * nearCoc);
    imageStore(result, ip, vec4(c, y * y + v0 * keep) * phases);
    imageStore(cover, ip, vec4(1. - (1. - near.a) * (1. - top.a)));
    // The guides describe what stands behind; the near layer lets go of them.
    float blur = (1. - near.a) * (wb > 0. ? farR * wb / max(seen, 1e-4) : min(abs(g.w), marked ? 6. : 2.)) + wideNear.y;
    // On the border of two circles the far layer keeps only the wider one and its
    // share understates the blur: the guide's own surface knows its circle.
    if (!marked) blur = max(blur, (1. - near.a) * min(abs(g.w), 5.));
    if (abs(g.w) >= 2047.) g.w = sign(g.w);
    float veil = wideNear.x;
    // The paint behind does not colour the light in front of it.
    vec3 paint = mix(g.rgb, vec3(1.), veil);
    paint = (c + 1e-5) / (base / max(paint, vec3(.05)) + top.rgb + 1e-5);
    imageStore(albedoGuide, ip, vec4(paint, g.w < 0. && near.a < .5 ? -blur - .004 : blur));
}
