// SPDX-License-Identifier: MIT
// The painted set of a recorded drawing: the sky, flat cards and the light around lamps. Cards behind the
// figures and cards before them go to two pictures, since the figures are drawn in between.
#if defined(SKY)
layout(location = 0) uniform vec4 zenith_; // colour, cover of the clouds
layout(location = 1) uniform vec4 middle_; // colour, seconds
layout(location = 2) uniform vec3 horizon_;
layout(location = 3) uniform vec4 moon; // direction, tangent of its radius or 0
layout(location = 4) uniform float phase;
layout(location = 5) uniform int painted; // the sky comes as a picture
layout(binding = 0) uniform sampler2D picture;
#ifdef VERTEX_PASS
void main() { gl_Position = vec4(gl_VertexID == 1 ? 3. : -1., gl_VertexID == 2 ? 3. : -1., 0., 1.); }
#else
layout(location = 0) out vec4 color;
float cloud(vec2 p, int seed) {
    float sum = 0., weight = .5;
    for (int i = 0; i < 5; ++i) {
        sum += weight * (.5 + .5 * inkNoise(p, seed + i));
        p = p * 2.03 + 17.1;
        weight *= .5;
    }
    return sum / .97;
}
void main() {
    vec2 p = gl_FragCoord.xy;
    if (painted > 0) {
        vec3 root = textureLod(picture, p / size.xy, 0.).rgb;
        color = vec4(root * root, 1.);
        return;
    }
    vec3 d = normalize(ahead.xyz + right.xyz * ((p.x - aim.x) / eye.w) + up.xyz * ((aim.y - p.y) / eye.w));
    float flat_ = length(d.xy), t = clamp(d.z / max(.2, flat_) / .55, 0., 1.);
    vec3 c = t < .45 ? mix(horizon_, middle_.rgb, t / .45) : mix(middle_.rgb, zenith_.rgb, (t - .45) / .55);
    vec2 w = d.xy / max(flat_, 1e-5);
    float el = d.z / max(.2, flat_);
    // Two lattices, one along each axis: a single one would tear where its angle starts again.
    float n = mix(cloud(vec2(w.x * 3.1 + middle_.w * .004, el * 7.), 40),
                  cloud(vec2(w.y * 3.1 + 17. - middle_.w * .004, el * 7.), 50), smoothstep(.35, .65, w.x * w.x));
    c = mix(c, horizon_, smoothstep(.45, .75, n) * zenith_.w * smoothstep(0., .35, flat_));
    float z = dot(d, moon.xyz);
    if (moon.w > 0. && z > .2) {
        vec3 side = normalize(cross(moon.xyz, vec3(0., 0., 1.))), top = cross(side, moon.xyz);
        vec2 u = vec2(dot(d, side), -dot(d, top)) / z / moon.w;
        float radius = moon.w * eye.w, away = length(u), full = cos(6.2831853 * phase);
        const vec3 pale = vec3(243., 236., 210.) / 255.;
        float disc = clamp((1. - away) * radius + .5, 0., 1.), rim_ = full * sqrt(clamp(1. - u.y * u.y, 0., 1.));
        float lit = clamp((phase < .5 ? u.x - rim_ : -u.x - rim_) * radius + .5, 0., 1.) * disc, share = (1. - full) * .5;
        float spots = max(1. - length(u + vec2(.3, .2)) / .34, 1. - length(u - vec2(.25, .35)) / .26);
        float glow = exp(-pow(max(away - 1., 0.), 1.1) * 1.15) * .42 * (.25 + .75 * share) * (1. - disc) *
                     smoothstep(4.5, 3.6, away);
        c = screenOver(c, glow * pale * .8);
        c = screenOver(c, disc * (.42 * (.25 + .75 * share) + .03) * pale * .8);
        c = mix(c, pale * (1. - .1 * smoothstep(.02, .08, spots)), lit);
    }
    color = vec4(c, 1.);
}
#endif
#elif defined(HALO)
layout(location = 0) uniform vec4 lamp; // place, radius in metres
layout(location = 1) uniform vec4 tint; // colour, strength; below zero what the cards leave of it is known
layout(location = 2) uniform float solid; // 1 when only what stands there can glow
layout(binding = 0) uniform sampler2D depth;
#ifdef VERTEX_PASS
layout(location = 0) out vec2 at;
layout(location = 1) flat out float open;
void main() {
    vec3 d = lamp.xyz - eye.xyz;
    float z = dot(d, ahead.xyz);
    vec2 middle = vec2(dot(d, right.xyz), -dot(d, up.xyz)) / max(z, 1e-3) * eye.w;
    float radius = lamp.w / max(z, 1e-3) * eye.w;
    // The part of a small disc around the lamp that no card hides.
    float seen_ = 0., slack = max(.05, .025 * z);
    vec2 share = vec2(textureSize(depth, 0)) / size.xy;
    for (int i = 0; tint.w > 0. && i < 25; ++i) {
        vec2 p = middle + (vec2(i % 5, i / 5) - 2.) * .06 * radius + aim.xy;
        seen_ += float(texelFetch(depth, clamp(ivec2(p * share), ivec2(0), textureSize(depth, 0) - 1), 0).r <= size.z / max(z - slack, .02));
    }
    open = tint.w > 0. ? tint.w * seen_ / 25. : -tint.w;
    at = (vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2. - 1.) * 1.6;
    gl_Position = z < .2 || open < .002 ? vec4(2., 2., 0., 1.) : vec4((aim.xy + middle + at * radius) * 2. / size.xy - 1., 0., 1.);
}
#else
layout(location = 0) in vec2 at;
layout(location = 1) flat in float open;
layout(location = 0) out vec4 color;
void main() {
    float d = dot(at, at);
    if (d > 2.56 || (solid > .5 && texelFetch(depth, ivec2(gl_FragCoord.xy), 0).r <= 0.))
        discard;
    color = vec4(tint.rgb * open * (exp(-d * 2.2) * .62 + exp(-d * 14.) * .38) * min(1., (2.56 - d) * .8), 0.);
}
#endif
#else
layout(location = 0) uniform vec3 place;
layout(location = 1) uniform vec3 side;
layout(location = 2) uniform vec3 top;
layout(location = 3) uniform vec4 box;    // left, right, bottom, top of what shows
layout(location = 4) uniform vec4 extent; // the same of the whole picture
layout(location = 5) uniform vec4 tint;   // factor, cover
layout(location = 6) uniform float slack;
layout(location = 7) uniform int mode; // 1 before the figures, 2 depth alone, 4 without figures, 8 a reflection, half as sharp,
                                    // 16 painted last, may sink into a figure by `slack`
layout(location = 8) uniform vec4 fog; // colour, share per metre
layout(location = 9) uniform float fogFrom;
layout(location = 10) uniform vec4 part; // see InkCard::part
layout(binding = 0) uniform sampler2D picture;
layout(binding = 1) uniform sampler2D near; // see ink_near.glsl
#ifdef VERTEX_PASS
layout(location = 0) out vec2 card;
layout(location = 1) out float away;
void main() {
    vec2 q = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    card = mix(max(box.xz, part.xz), min(box.yw, part.yw), q);
    vec3 d = place + side * card.x + top * card.y - eye.xyz;
    // A few pixels more on each side, so that the border can end softly.
    float z = max(dot(d, ahead.xyz), size.z);
    float facing = abs(dot(normalize(cross(side, top)), normalize(d)));
    card += (q * 2. - 1.) * min(.25, 2. * z / eye.w / max(.05, facing));
    d = place + side * card.x + top * card.y - eye.xyz;
    away = dot(d, ahead.xyz);
    gl_Position = vec4(dot(d, right.xyz) * 2. * eye.w / size.x, -dot(d, up.xyz) * 2. * eye.w / size.y, size.z, away);
    gl_Position.xy += (aim.xy * 2. / size.xy - 1.) * away;
}
#else
layout(location = 0) in vec2 card;
layout(location = 1) in float away;
layout(location = 0) out vec4 color;
void main() {
    // A hair wider, so that no pixel falls between two parts.
    bool out_ = any(lessThan(card, part.xz - 1e-5)) || any(greaterThan(card, part.yw + 1e-5));
    vec2 wide = fwidth(card) + 1e-9, a = (card - box.xz) / wide, b = (box.yw - card) / wide;
    // A floor seen at a low angle: between the sharpness of its short side and that of its long one.
    vec2 whole = vec2(extent.y - extent.x, extent.w - extent.z), dense = vec2(textureSize(picture, 0)) / whole;
    vec2 across = dFdx(card) * dense, down = dFdy(card) * dense;
    float major = sqrt(max(dot(across, across), dot(down, down))), area = abs(across.x * down.y - across.y * down.x);
    vec4 c = textureLod(picture, vec2(card.x - extent.x, extent.w - card.y) / whole, .5 * log2(sqrt(area) * major + 1e-18) + float((mode & 8) >> 3));
    c *= clamp(min(min(a.x, b.x), min(a.y, b.y)) + .75, 0., 1.) * tint.w;
    if (out_ || c.a <= .002)
        discard;
    // The nearest figure in this pixel decides whether the card belongs before or behind it. It may sink a
    // little: a saucer lies on a floor that is flat only in the painting.
    float figure = (mode & 12) == 0 ? texelFetch(near, ivec2(gl_FragCoord.xy), 0).r : 0.;
    bool front = figure > 0. && 1. / max((mode & 16) == 16 ? away - slack : away + .03, 1e-3) > figure;
    if (front != ((mode & 1) == 1))
        discard;
    if ((mode & 2) == 2) {
        if (c.a <= .51)
            discard;
        gl_FragDepth = size.z / away;
    } else
        gl_FragDepth = size.z / max(away - slack, size.z);
    color = vec4(mix(c.rgb * tint.rgb, fog.rgb * c.a, mistAmount(away, fog.w, fogFrom)), c.a);
}
#endif
#endif
