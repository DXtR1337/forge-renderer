layout(local_size_x = 8, local_size_y = 8) in;
layout(location = 0) uniform int frame;
layout(rgba8, binding = 0) writeonly uniform image2D dest;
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
void main() {
    ivec2 ij = ivec2(gl_GlobalInvocationID.xy), sz = imageSize(dest);
    if (any(greaterThanEqual(ij, sz)))
        return;
    vec2 texel = 1. / vec2(sz), uv = (vec2(ij) + .5) * texel;
    vec2 q = uv - .5;
    float l = log2(float(sz.x) / 1920.);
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
