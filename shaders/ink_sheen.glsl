// SPDX-License-Identifier: MIT
// Light around bodies that shine, and floors that show the set: varnish and water on a street.
layout(local_size_x = 8, local_size_y = 8) in;
layout(location = 0) uniform int step_;
layout(location = 1) uniform vec4 spread;
layout(location = 2) uniform vec4 share;
layout(binding = 0) uniform sampler2D source;
layout(binding = 1) uniform sampler2D second;
layout(binding = 2) uniform sampler2D depth;
layout(binding = 3) uniform sampler2D ground;
layout(binding = 0) writeonly uniform image2D dest;
layout(binding = 1) writeonly uniform image2D other;
#define EACH                                       \
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), n = imageSize(dest); \
    if (any(greaterThanEqual(p, n)))               \
        return;
#if defined(GLOW)
// 0: a quarter of the picture out of the samples of the bodies, `spread.x` of them to a texel on each axis.
// 1 and 2: rows and columns of a blur, spread.x is its deviation, columns are added with the share share.x.
// 3: over the picture.
layout(binding = 2, rgba16f) uniform image2D sum_;
void main() {
    EACH
    if (step_ == 0) {
        int k = int(spread.x);
        vec3 c = vec3(0.);
        for (int y = 0; y < k; ++y)
            for (int x = 0; x < k; ++x) {
                vec4 s = texelFetch(source, min(p * k + ivec2(x, y), textureSize(source, 0) - 1), 0);
                c += s.a > 0. && s.a < .75 ? s.rgb : vec3(0.);
            }
        imageStore(dest, p, vec4(c / float(k * k), 1.));
    } else if (step_ < 3) {
        vec3 c = texelFetch(source, p, 0).rgb;
        float all = 1.;
        for (int i = 1; i <= int(ceil(3. * spread.x)); ++i) {
            float g = exp(-.5 * float(i * i) / (spread.x * spread.x));
            ivec2 o = step_ == 1 ? ivec2(i, 0) : ivec2(0, i);
            c += g * (texelFetch(source, min(p + o, n - 1), 0).rgb + texelFetch(source, max(p - o, ivec2(0)), 0).rgb);
            all += 2. * g;
        }
        c /= all;
        if (step_ == 1)
            imageStore(dest, p, vec4(c, 1.));
        else
            imageStore(sum_, p, vec4(share.x * c + (share.y > 0. ? vec3(0.) : imageLoad(sum_, p).rgb), 1.));
    } else {
        vec4 c = texelFetch(source, p, 0);
        vec3 g = clamp(textureLod(second, (vec2(p) + .5) / vec2(n), 0.).rgb * share.x, 0., 1.);
        imageStore(dest, p, vec4(1. - (1. - clamp(c.rgb, 0., 1.)) * (1. - g), c.a));
    }
}
#else
layout(location = 3) uniform vec4 box;   // x, x, y, y of what shines
layout(location = 4) uniform vec4 place_; // height, corner of the map, one over its cell or 0 without one
vec3 mirrored(ivec2 q) {
    vec3 c = clamp(texelFetch(source, q, 0).rgb, 0., share.w > 0. ? 4. : 1.6);
    float m = max(c.r, max(c.g, c.b));
    return share.w > 0. && m > .7 ? c * (.7 + .3 * (1. - exp((.7 - m) / .3))) / m : c;
}
float normalCdf(float x) { return .5 + .5 * tanh(x * (.7979 + .0714 * x * x)); }
bool onFloor(vec2 p, out vec2 at) {
    vec2 q = (p - .5 * size.xy) / eye.w;
    vec3 way = ahead.xyz + right.xyz * q.x - up.xyz * q.y;
    float t = (place_.x - eye.z) / way.z;
    at = eye.xy + way.xy * t;
    return t > 0.;
}
float cover(vec2 p) {
    vec2 a, b, c;
    if (!onFloor(p, a) || !onFloor(p + vec2(1., 0.), b) || !onFloor(p + vec2(0., 1.), c))
        return 0.;
    vec2 wide = max(abs(b - a) + abs(c - a), 1e-5);
    vec4 in_ = clamp(vec4(a - box.xz, box.yw - a) / wide.xyxy + .5, 0., 1.);
    float m = in_.x * in_.y * in_.z * in_.w;
    if (place_.w > 0. && m > 0.) {
        vec2 whole = vec2(textureSize(ground, 0));
        #define AT(q) textureLod(ground, ((q) - place_.yz) * place_.w / whole, 0.).r
        float v = AT(a), g = length(vec2(AT(b) - v, AT(c) - v));
        m *= clamp((v - .5) / max(1.6 * g, .004) + .5, 0., 1.);
    }
    return m;
}
// The mirrored picture has half the size. 0: rows of a soft and of a flat blur, 1: columns of the soft one,
// 2: both drawn down into streaks, 3: on the floor.
void main() {
    EACH
    if (step_ < 2) {
        vec3 a = vec3(0.), b = vec3(0.);
        float all = 0.;
        int r = int(ceil(3. * spread.x));
        for (int i = -r; i <= r; ++i) {
            ivec2 q = clamp(p + (step_ == 0 ? ivec2(i, 0) : ivec2(0, i)), ivec2(0), n - 1);
            float g = exp(-.5 * float(i * i) / (spread.x * spread.x));
            a += g * (step_ == 0 ? mirrored(q) : texelFetch(source, q, 0).rgb);
            all += g;
        }
        imageStore(dest, p, vec4(a / all, 1.));
        if (step_ == 1)
            return;
        r = int(spread.y);
        for (int i = -r; i <= r; ++i)
            b += mirrored(ivec2(clamp(p.x + i, 0, n.x - 1), p.y));
        imageStore(other, p, vec4(b / float(2 * r + 1), 1.));
        return;
    }
    if (step_ == 2) {
        vec3 a = vec3(0.), b = vec3(0.);
        int l = int(spread.z), s = int(spread.w);
        for (int i = -l; i <= l; ++i)
            a += texelFetch(source, ivec2(p.x, clamp(p.y + i, 0, n.y - 1)), 0).rgb;
        for (int i = -s; i <= s; ++i)
            b += texelFetch(second, ivec2(p.x, clamp(p.y + i, 0, n.y - 1)), 0).rgb;
        imageStore(dest, p, vec4(share.y * a / float(2 * l + 1) + share.z * b / float(2 * s + 1), 1.));
        return;
    }
    vec4 c = texelFetch(source, p, 0);
    float d = texelFetch(depth, p, 0).r;
    vec2 at = (vec2(p) + .5 - .5 * size.xy) / eye.w;
    float z = eye.z + (ahead.z + right.z * at.x - up.z * at.y) * size.z / max(d, 1e-9);
    if (d > 0. && abs(z - place_.x) < .018) {
        float m = 0.;
        for (int i = 0; i < 4; ++i) // about as soft as the brush that lays the shine
            m += .25 * cover(vec2(p) + .5 + vec2(i & 1, i >> 1) * 1.5 - .75);
        if (m > 0.) {
            vec3 light_ = textureLod(second, (vec2(p) + .5) / size.xy, 0.).rgb * share.x;
            if (share.w > 0.)
                light_ *= .75 + .3 * (c.r + c.g + c.b);
            else
                c.rgb *= 1. - .4 * m * min(1., share.x);
            c.rgb = mix(c.rgb, 1. - (1. - clamp(c.rgb, 0., 1.)) * (1. - clamp(light_ * (share.w > 0. ? 1. : m), 0., 1.)), share.w > 0. ? m : 1.);
        }
    }
    imageStore(dest, p, c);
}
#endif
