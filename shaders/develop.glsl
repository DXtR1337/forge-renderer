layout(local_size_x = 8, local_size_y = 8) in;
layout(location = 0) uniform int frame;
#ifndef OUTPUT_FORMAT
#define OUTPUT_FORMAT rgba8
#endif
layout(OUTPUT_FORMAT, binding = 0) writeonly uniform image2D dest;
layout(binding = 7) uniform sampler2D geometry;
layout(binding = 9) uniform sampler2D hdr;
struct Light {
    vec4 pos, flux, r, u;
};
layout(std140, binding = 0) uniform StageBlock {
    vec4 lens[16];
    Light light[32];
};
float Y(vec3 a) {
    return dot(a, vec3(.2126, .7152, .0722));
}
float sat(float v) {
    return clamp(v, 0., 1.);
}
vec3 aces(vec3 x) {
    return clamp((x * (2.51 * x + .03)) / (x * (2.43 * x + .59) + .14), 0., 1.);
}
vec3 glow(vec2 uv, float lod) {
    vec3 h = textureLod(hdr, uv, lod).rgb;
    return h * smoothstep(.125, 1.8, Y(h));
}
vec3 spread(vec2 uv, float lod, vec2 scale) {
    vec3 a = vec3(0);
    for (int i = 0; i < 6; i++)
        a += glow(uv + vec2(cos(float(i) * 1.0472), sin(float(i) * 1.0472)) * scale * exp2(lod) * .74, lod);
    return a / 6.;
}
#ifdef FILM_PRINT
// The film path grades like a print. x: curve (0 uses the plain one below),
// y: halation, z: anamorphic flare, w: grain.
layout(location = 1) uniform vec4 print;
// x: glow of the lamps in mist, y: vignette, z: aberration, w: 1 with depth layers.
layout(location = 2) uniform vec4 optics;
layout(binding = 22) uniform sampler2D cover;
float hash12(vec2 p) {
    vec3 a = fract(vec3(p.xyx) * .1031);
    a += dot(a, a.yzx + 33.33);
    return fract((a.x + a.y) * a.z);
}
// Value noise at a fixed print scale. Two octaves clump the grain so it
// survives a delivery codec instead of becoming sub-pixel noise.
float grainNoise(vec2 p, float seed) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3. - 2. * f);
    vec2 o = vec2(seed * 17.13, seed * 3.71);
    float a = hash12(i + o), b = hash12(i + vec2(1, 0) + o), c = hash12(i + vec2(0, 1) + o), d = hash12(i + vec2(1) + o);
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y) - .5;
}
// Bright-pass at one pyramid level. The knee keeps ordinary surfaces out.
vec3 bright(vec2 uv, float lod, float knee) {
    vec3 h = textureLod(hdr, uv, lod).rgb;
    float y = Y(h);
    return h * (max(0., y - knee) / max(y, 1e-4));
}
vec3 ring(vec2 uv, float lod, vec2 texel, float knee) {
    vec3 a = vec3(0);
    float r = exp2(lod) * .74;
    for (int i = 0; i < 4; i++) {
        float ang = float(i) * 1.5708 + .3927 + .7854 * mod(floor(lod), 2.);
        a += bright(uv + vec2(cos(ang), sin(ang)) * texel * r, lod, knee);
    }
    return a * .25;
}
// Toe with a true black and a long shoulder. Matches the plain print
// at mid grey; the shoulder compresses instead of clipping.
vec3 filmCurve(vec3 x) {
    x = max(x, vec3(0.));
    x = x / (1. + x * (1. / 24.));
    vec3 y = (x * (2.51 * x + .03)) / (x * (2.43 * x + .59) + .14);
    return clamp(y, 0., 1.);
}
vec3 filmPrint(ivec2 ij, ivec2 sz, vec2 uv, vec2 texel, vec2 q, float l) {
    float edge = smoothstep(.08, .5, dot(q, q));
    vec3 col = texelFetch(hdr, ij, 0).rgb;
    // Lateral colour only towards the corners.
    float dx = texel.x * 2.2 * optics.z * edge;
    col.r = textureLod(hdr, uv + q * dx, 0.).r;
    col.b = textureLod(hdr, uv - q * dx, 0.).b;
    // Multi-scale glow: several radii with their own knees, not one blob.
    vec3 g1 = ring(uv, max(.8, 1.6 + l), texel, .55), g2 = ring(uv, max(1.2, 2.8 + l), texel, .7);
    vec3 g3 = ring(uv, 4.0 + l, texel, .85), g4 = ring(uv, 5.4 + l, texel, 1.);
    vec3 topSum = g1 * .32 + g2 * .28 + g3 * .23 + g4 * .17;
    // Halation: light scattered back through the red-sensitive layer. Only
    // around real highlights, warm red-orange, tight then a soft skirt.
    float halo = max(0., Y(g2) - .9) * .6 + max(0., Y(g3) - 1.) * .4;
    vec3 halation = vec3(1., .30, .085) * halo * .14 * print.y;
    // Anamorphic streak from genuinely bright sources only.
    vec3 line = vec3(0.);
    if (print.z > 0.) {
        for (int i = -7; i <= 7; i++) {
            float u = float(i) / 7.;
            line += bright(uv + vec2(u * abs(u) * .16, 0), max(1., l + 3.), 3.2) * (1. - abs(u)) * (1. - abs(u));
        }
        line *= vec3(.55, .78, 1.) * .018 * print.z;
    }
    vec3 local = textureLod(hdr, uv, 1.05).rgb;
    float lock = 1. - smoothstep(.15, .83, abs(Y(local) - Y(col)));
    col = max(vec3(.0), col + (col - local) * (.05 * lock));
    col += lens[7].w * topSum * .9 + halation + line;
    // Natural falloff at the edges only, in scene light.
    col *= 1. - .30 * optics.y * smoothstep(.10, .62, dot(q, q));
    col *= lens[7].z;
    vec3 a = filmCurve(col * .76);
    vec3 b = filmCurve(vec3(Y(col)) * .76);
    vec3 film = mix(a, b, .08);
    film = mix(vec3(Y(film)), film, lens[7].y);
    film = pow(max(film, vec3(0)), vec3(1. / 2.24));
    if (lens[4].w > .003 && optics.x > 0.) {
        vec3 mist = vec3(0.);
        float z = texelFetch(geometry, ij, 0).w;
        vec3 Z = lens[3].xyz, X = lens[1].xyz, U = lens[2].xyz;
        vec3 dir = normalize(Z + (X * q.x - U * q.y * (float(sz.y) / float(sz.x))) * 36. / lens[0].w);
        for (int j = 0; j < int(lens[8].z); j++) {
            Light p = light[j];
            float r = p.pos.w;
            if (r <= .032 || r > .752 || p.flux.w < .658 || dot(p.r.xyz, p.r.xyz) > .0001)
                continue;
            vec3 d = p.pos.xyz - lens[0].xyz;
            float t = dot(d, dir), sa = (z - t) / (r + .0001);
            if (t < .5 * r || sa < -1.5)
                continue;
            vec3 off = t * dir - d;
            float value = 1. / (1. + dot(off, off) / ((r + .11) * (r + .11)));
            mist += p.flux.rgb * value * smoothstep(-1.5, .4, sa) * min(3., sqrt(p.flux.w) / 1.57);
        }
        if (optics.w > 0.) mist *= 1. - texelFetch(cover, ij, 0).x;
        film += (1. - film) * sqrt(clamp(mist, vec3(0.), vec3(7.31))) * min(.087, lens[4].w * 3.) * optics.x;
    }
    // Print density. Cool shadows and warm highlights are
    // multiplicative, so black stays black; skin hues keep their tone.
    float density = Y(film);
    vec3 silver = pow(clamp(film, 0., 1.16), vec3(1.06, 1.06, 1.05));
    float chroma = max(silver.r, max(silver.g, silver.b)) - min(silver.r, min(silver.g, silver.b));
    float hue = silver.r > silver.b ? (silver.g - silver.b) / max(chroma, 1e-4) : 0.;
    float skin = smoothstep(.04, .12, chroma) * (1. - smoothstep(.5, .75, chroma / max(silver.r, 1e-4))) *
                 smoothstep(.15, .35, hue) * (1. - smoothstep(.75, .95, hue));
    float shade = 1. - smoothstep(.04, .42, density);
    float light = smoothstep(.45, .92, density);
    vec3 split = mix(vec3(1.), vec3(.93, .985, 1.075), shade) * mix(vec3(1.), vec3(1.035, 1.005, .955), light);
    silver *= mix(split, vec3(1.), .6 * skin);
    return clamp(silver, 0., 1.);
}
// Grain lives in density: strongest in the mid-tones, small in deep shadow and
// highlights. Two-pixel clumps at UHD, fresh every frame.
vec3 filmGrain(ivec2 ij, float width, vec3 silver) {
    float density = Y(silver), fr = float(frame % 997);
    vec2 gp = vec2(ij) / max(1., width / 1920.);
    float g = grainNoise(gp * .78, fr) * .62 + grainNoise(gp * 1.55 + 19.7, fr + .5) * .38;
    float gc = grainNoise(gp * 1.1 + 7.3, fr + .25);
    float amount = print.w * (.010 + .046 * density * (1. - density) + .006 * (1. - density));
    return clamp(silver + amount * (g * vec3(1.) + .22 * gc * vec3(.6, -.4, -.2)), 0., 1.);
}
#endif
void main() {
    ivec2 ij = ivec2(gl_GlobalInvocationID.xy), sz = imageSize(dest);
    if (any(greaterThanEqual(ij, sz)))
        return;
    vec2 texel = 1. / vec2(sz), uv = (vec2(ij) + .5) * texel;
    vec2 q = uv - .5;
    float l = log2(float(sz.x) / 1920.);
#ifdef FILM_PRINT
    if (print.x > 0.) {
        vec3 silver = filmPrint(ij, sz, uv, texel, q, l);
        silver *= 1. - .12 * optics.y * smoothstep(.12, .42, dot(q, q));
        imageStore(dest, ij, vec4(filmGrain(ij, float(sz.x), silver), 1.));
        return;
    }
#endif
    vec3 col = texelFetch(hdr, ij, 0).rgb;
    float dx = texel.x * .9 * dot(q, q);
    col.r = textureLod(hdr, uv + q * dx, 0.).r;
    col.b = textureLod(hdr, uv - q * dx, 0.).b;
    vec3 soft = spread(uv, max(.8, 2.4 + l), texel) * .33 + spread(uv, max(1.4, 4.2 + l), texel) * .34 +
                spread(uv, 6. + l, texel) * .33;
    vec3 line = vec3(0.);
    // Preserve the clear edge of a reflected lamp in the primary surface.
    vec3 local = textureLod(hdr, uv, 1.05).rgb;
    float lock = 1. - smoothstep(.15, .83, abs(Y(local) - Y(col)));
    col = max(vec3(.0), col + (col - local) * (.071 * lock));
    for (int i = -9; i <= 9; i++) {
        float u = float(i) / 9.;
        line += glow(uv + vec2(u * abs(u) * .124, 0), max(1., l + 3.1)) * (1. - abs(u));
    }
    col += lens[7].w * (soft + .021 * line * vec3(.74, .85, 1.));
    col *= 1.02 - .57 * dot(q, q);
    col *= lens[7].z;
    vec3 a = aces(col * .76);
    vec3 b = aces(vec3(Y(col)) * .76);
    vec3 film = mix(a, b, .065);
    film = mix(vec3(Y(film)), film, lens[7].y);
    film = pow(max(film, vec3(0)), vec3(1. / 2.24));
    film = film * vec3(.994, .99, .985) + vec3(.005, .011, .018);
    if (lens[4].w > .003) {
        vec3 mist = vec3(0.);
        float z = texelFetch(geometry, ij, 0).w;
        vec3 Z = lens[3].xyz, X = lens[1].xyz, U = lens[2].xyz;
        vec3 dir = normalize(Z + (X * q.x - U * q.y * (float(sz.y) / float(sz.x))) * 36. / lens[0].w);
        for (int j = 0; j < int(lens[8].z); j++) {
            Light p = light[j];
            float r = p.pos.w;
            if (r <= .032 || r > .752 || p.flux.w < .658 || dot(p.r.xyz, p.r.xyz) > .0001)
                continue;
            vec3 d = p.pos.xyz - lens[0].xyz;
            float t = dot(d, dir), sa = (z - t) / (r + .0001);
            if (t < .5 * r || sa < -1.5)
                continue;
            vec3 off = t * dir - d;
            float value = 1. / (1. + dot(off, off) / ((r + .11) * (r + .11)));
            mist += p.flux.rgb * value * smoothstep(-1.5, .4, sa) * min(3., sqrt(p.flux.w) / 1.57);
        }
        film += (1. - film) * sqrt(clamp(mist, vec3(0.), vec3(7.31))) * min(.087, lens[4].w * 3.);
    }
    float grain =
        fract(52.982 * fract(dot(vec2(ij) + vec2(23.5, 91.87) * float(frame), vec2(.06711056, .00583715)))) -
        .5;
    imageStore(dest, ij, vec4(film + grain * .0065, 1.));
}
