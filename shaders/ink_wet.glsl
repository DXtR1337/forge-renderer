// SPDX-License-Identifier: MIT
// Wet stone under a recorded set. The cards stand once more below the floor, in half the size of the picture.
// On stone their lights run down in long streaks, in puddles they stay sharp, and drops of rain draw rings.
#if defined(RINGS)
layout(location = 0) uniform vec4 drop; // place, age from 0 to 1
#ifdef VERTEX_PASS
layout(location = 0) out vec2 at; // pixels from the middle
layout(location = 1) flat out vec4 ring; // half axes, height of the splash, age
void main() {
    vec3 d = drop.xyz - eye.xyz;
    float z = dot(d, ahead.xyz), zoom = eye.w / max(z, 1e-3), wide = (.03 + .20 * drop.w) * zoom;
    ring = vec4(wide, wide * max(.08, abs(ahead.z) + .02) * 1.1, drop.w < .25 ? .10 * (1. - 4. * drop.w) * zoom : 0., drop.w);
    vec2 middle = vec2(dot(d, right.xyz), -dot(d, up.xyz)) * zoom, side = vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2. - 1.;
    vec2 most = vec2(ring.x, max(ring.y, ring.z)) + 3.;
    at = side * most;
    gl_Position = z < .4 || wide < 1.2 ? vec4(2., 2., 0., 1.) : vec4((aim.xy + middle + at) * 2. / size.xy - 1., 0., 1.);
}
#else
layout(location = 0) in vec2 at;
layout(location = 1) flat in vec4 ring;
layout(location = 0) out vec4 light_;
void main() {
    // Lines of whole pixels, as the film has them.
    float unit = up.w / 1.25, thick = max(1., floor(1.3 * unit)), thin = max(1., floor(1.2 * unit));
    vec2 q = at / ring.xy;
    float f = length(q), away = abs(f - 1.) / max(length(q / ring.xy) / max(f, 1e-4), 1e-6);
    float v = pow(1. - ring.w, 1.2) * clamp(.5 * thick + .5 - away, 0., 1.);
    if (ring.z > 0.) {
        vec2 d = vec2(at.x, max(at.y, 0.) + max(-at.y - ring.z, 0.));
        v = max(v, .9 * clamp(.5 * thin + .5 - length(d), 0., 1.));
    }
    if (v <= 0.)
        discard;
    light_ = vec4(v);
}
#endif
#else
layout(local_size_x = 8, local_size_y = 8) in;
layout(location = 0) uniform int step_;
layout(location = 1) uniform vec4 spread; // deviations of the two blurs, half lengths of the two streaks
layout(location = 2) uniform vec4 floors; // heights that stand under water
layout(location = 3) uniform vec4 water;  // how many heights, wet only below this y, strength, 1 with rings
layout(location = 4) uniform vec4 puddle; // the large one: middle and half axes
layout(location = 5) uniform vec3 edge;   // colour that catches on the border of water
layout(binding = 0) uniform sampler2D source; // the set, or the mirrored one
layout(binding = 1) uniform sampler2D second;
layout(binding = 2) uniform sampler2D depth;
layout(binding = 3) uniform sampler2D noise;
layout(binding = 4) uniform sampler2D rings;
layout(binding = 5) uniform sampler2D pools; // cover of the puddles, 0 off the floor and else 1 + that
layout(binding = 6) uniform sampler2D around; // brightness around a pixel
layout(binding = 0) writeonly uniform image2D dest;
layout(binding = 1) writeonly uniform image2D other;
vec3 place(ivec2 p, float d) {
    vec2 q = (vec2(p) + .5 - aim.xy) / eye.w;
    return eye.xyz + (ahead.xyz + right.xyz * q.x - up.xyz * q.y) * size.z / d;
}
vec3 bright(vec3 c) { return c * clamp((max(c.r, max(c.g, c.b)) - .30) / .45, 0., 1.); }
float mean(vec3 c) { return (c.r + c.g + c.b) / 3.; }
float mirrored(float t) { return 511. - abs(mod(t + 5110., 1022.) - 511.); }
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (step_ < 3) { // in half the size
        ivec2 n = imageSize(dest);
        if (any(greaterThanEqual(p, n)))
            return;
        if (step_ == 2) { // streaks, and the brightness of the set for the next step
            vec3 long_ = vec3(0.), short_ = vec3(0.);
            int a = int(spread.z), b = int(spread.w);
            for (int i = -a; i <= a; ++i)
                long_ += texelFetch(second, ivec2(p.x, clamp(p.y + i, 0, n.y - 1)), 0).rgb;
            for (int i = -b; i <= b; ++i)
                short_ += bright(texelFetch(source, ivec2(p.x, clamp(p.y + i, 0, n.y - 1)), 0).rgb);
            imageStore(dest, p, vec4(.6 * long_ / float(2 * a + 1) + .6 * short_ / float(2 * b + 1), 1.));
            return;
        }
        vec3 sharp = vec3(0.), soft = vec3(0.);
        float x = 0., y = 0.;
        int r = int(ceil(3. * max(spread.x, spread.y)));
        for (int i = -r; i <= r; ++i) {
            ivec2 q = clamp(p + (step_ == 0 ? ivec2(i, 0) : ivec2(0, i)), ivec2(0), n - 1);
            float g = exp(-.5 * float(i * i) / (spread.x * spread.x)), h = exp(-.5 * float(i * i) / (spread.y * spread.y));
            vec3 c = texelFetch(source, q, 0).rgb;
            sharp += g * c;
            soft += h * (step_ == 0 ? bright(c) : texelFetch(second, q, 0).rgb);
            x += g;
            y += h;
        }
        imageStore(dest, p, vec4(sharp / x, 1.));
        imageStore(other, p, vec4(soft / y, 1.));
        return;
    }
    if (step_ < 5) { // a square window over the brightness, in half the size
        ivec2 n = imageSize(dest);
        if (any(greaterThanEqual(p, n)))
            return;
        int r = int(spread.x);
        float sum = 0.;
        for (int i = -r; i <= r; ++i) {
            ivec2 q = clamp(p + (step_ == 3 ? ivec2(i, 0) : ivec2(0, i)), ivec2(0), n - 1);
            sum += step_ == 3 ? mean(textureLod(source, (vec2(q) + .5) / vec2(n), 0.).rgb) : texelFetch(source, q, 0).r;
        }
        imageStore(dest, p, vec4(sum / float(2 * r + 1)));
        return;
    }
    ivec2 extent = ivec2(size.xy);
    if (any(greaterThanEqual(p, extent)))
        return;
    float d = texelFetch(depth, p, 0).r;
    if (step_ == 5) { // where the water stands
        float v = 0.;
        if (d > 0.) {
            vec3 X = place(p, d);
            bool stone = false;
            for (int i = 0; i < int(water.x); ++i)
                stone = stone || abs(X.z - floors[i]) < .012;
            if (stone && X.y < water.y + .01) {
                vec2 e = (X.xy - puddle.xy) / puddle.zw;
                float a = atan(e.y, e.x), n = textureLod(noise, (vec2(mirrored(X.x * 34.), mirrored(X.y * 52.)) + .5) / 512., 0.).r;
                v = clamp((1. + .10 * sin(3. * a + 1.) + .06 * sin(7. * a) - length(e)) * 7., 0., 1.);
                v = 1. + max(v, clamp((n - .66) * 14., 0., 1.) * .9);
            }
        }
        imageStore(dest, p, vec4(v));
        return;
    }
    vec3 c = texelFetch(source, p, 0).rgb;
    float here = texelFetch(pools, p, 0).r;
    if (here < 1.) {
        imageStore(dest, p, vec4(c, 1.));
        return;
    }
    vec2 uv = (vec2(p) + .5) / size.xy;
    float lit = mean(c), near_ = textureLod(around, uv, 0.).r, wet = water.z;
    vec3 sharp = textureLod(second, uv, 0.).rgb, streak = textureLod(rings, uv, 0.).rgb;
    // Raised stones catch the light, the joints between them do not.
    vec3 stone = c * (1. - .30 * wet) + streak * clamp(.75 + 2.2 * (lit - near_) / max(near_, .03), .15, 1.8) * 1.05 * wet;
    vec3 pool = (c * .32 + sharp * .78 + streak * .35) * (1. + (water.w > 0. ? texelFetch(noise, p, 0).r * .9 : 0.));
    vec3 o = mix(stone, pool, (here - 1.) * min(1., wet * 1.3));
    float slope = 0., sigma = 1.1 * up.w / 1.25;
    int r = int(ceil(2.5 * sigma));
    float total = 0.;
    for (int y = -r; y <= r; ++y)
        for (int x = -r; x <= r; ++x) {
            float g = exp(-.5 * float(x * x + y * y) / (sigma * sigma));
            slope += g * float(y) * max(0., texelFetch(pools, clamp(p + ivec2(x, y), ivec2(0), extent - 1), 0).r - 1.);
            total += g;
        }
    // Eight times the slope of a smoothed step, as Sobel measures it.
    slope = clamp(slope / total / (sigma * sigma) * 8. * .5 * up.w / 1.25, -1., 1.);
    o += max(-slope, 0.) * clamp(d / size.z * 12. - .25, 0., 1.) * edge * .8 * wet;
    imageStore(dest, p, vec4(o, 1.));
}
#endif
