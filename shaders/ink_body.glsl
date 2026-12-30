// SPDX-License-Identifier: MIT
// The bodies of a set and the light of its lamps: balconies, seats, a crowd far away. Every triangle has a
// paint of its own. A body takes three calm tones from the lamps and strokes where it ends or folds, and
// then the lamps colour it together with the flat cards around it.
#if defined(BODY)
layout(std430, binding = 10) readonly buffer Triangles { uint data[]; };
layout(location = 0) uniform vec4 rowX; // place = rows * rest + w
layout(location = 1) uniform vec4 rowY;
layout(location = 2) uniform vec4 rowZ;
layout(location = 3) uniform vec4 tint; // factor of the paint
layout(binding = 0) uniform sampler2D cards;
#ifdef VERTEX_PASS
layout(location = 0) flat out vec3 face;
layout(location = 1) out vec3 normal;
layout(location = 2) out vec3 way;
layout(location = 3) flat out vec4 paint;
layout(location = 4) flat out vec2 brush;
vec3 unfold(uint bits) {
    vec2 q = unpackSnorm2x16(bits);
    vec3 n = vec3(q, 1. - abs(q.x) - abs(q.y));
    if (n.z < 0.)
        n.xy = (1. - abs(n.yx)) * vec2(n.x >= 0. ? 1. : -1., n.y >= 0. ? 1. : -1.);
    return normalize(n);
}
void main() {
    int base = gl_VertexID / 3 * 14, corner = gl_VertexID % 3;
    vec3 p[3];
    for (int i = 0; i < 3; ++i)
        p[i] = uintBitsToFloat(uvec3(data[base + 3 * i], data[base + 3 * i + 1], data[base + 3 * i + 2]));
    mat3 m = transpose(mat3(rowX.xyz, rowY.xyz, rowZ.xyz));
    // A mirrored body keeps the sides of its faces, so its normals turn with the signs of the cofactors.
    mat3 turn = transpose(inverse(m));
    face = turn * cross(p[1] - p[0], p[2] - p[0]);
    face /= max(length(face), 1e-12);
    normal = turn * unfold(data[base + 9 + corner]);
    normal /= max(length(normal), 1e-12);
    paint = unpackUnorm4x8(data[base + 12]);
    paint.rgb *= tint.rgb;
    brush = unpackHalf2x16(data[base + 13]);
    vec3 d = m * p[corner] + vec3(rowX.w, rowY.w, rowZ.w) - eye.xyz;
    way = -d;
    // Two sheets back to back in one plane: the one that looks at the lens hides the other.
    float hair = dot(face, way) < 0. ? 1. - 2e-5 : 1.;
    gl_Position = vec4(dot(d, right.xyz) * 2. * eye.w / size.x, -dot(d, up.xyz) * 2. * eye.w / size.y,
                       size.z * hair, dot(d, ahead.xyz));
    gl_Position.xy += (aim.xy * 2. / size.xy - 1.) * gl_Position.w;
}
#else
layout(location = 0) flat in vec3 face;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec3 way;
layout(location = 3) flat in vec4 paint;
layout(location = 4) flat in vec2 brush;
layout(location = 0) out vec4 color;
layout(location = 1) out vec4 shape; // the smooth normal and the one of the face, both folded
layout(location = 2) out vec2 pen;   // weight of the strokes / 4, grain of the brush
vec2 fold(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    return n.z >= 0. ? n.xy : (1. - abs(n.yx)) * vec2(n.x >= 0. ? 1. : -1., n.y >= 0. ? 1. : -1.);
}
void main() {
    // For each sample by itself, gl_SampleID stands for that.
    float z = gl_FragCoord.z;
    if (z < texelFetch(cards, ivec2(gl_FragCoord.xy), 0).r * .9985 && gl_SampleID >= 0)
        discard;
    vec3 n = normal / max(length(normal), 1e-9);
    if (dot(face, way) < 0.)
        n = -n;
    color = paint;
    shape = vec4(fold(n), fold(face));
    pen = vec2(brush.x / 4., brush.y);
}
#endif
#else
// Four samples to a pixel, in a turned grid: an edge that is nearly upright or level still gets four steps of
// cover. The passes below see them as a map of twice the size. SPOTS and ORDER come from the driver.
layout(binding = 0) uniform sampler2DMS depths;
layout(binding = 1) uniform sampler2DMS shapes;
layout(binding = 2) uniform sampler2DMS pens;
const vec2 spots[4] = vec2[](SPOTS);
const int order[4] = int[](ORDER);
vec4 sampled(sampler2DMS map, ivec2 q) { return texelFetch(map, q >> 1, order[(q.x & 1) | (q.y & 1) << 1]); }
vec2 spot(ivec2 q) { return vec2(q >> 1) + spots[(q.x & 1) | (q.y & 1) << 1]; }
vec3 unfold(vec2 q) {
    vec3 n = vec3(q, 1. - abs(q.x) - abs(q.y));
    if (n.z < 0.)
        n.xy = (1. - abs(n.yx)) * vec2(n.x >= 0. ? 1. : -1., n.y >= 0. ? 1. : -1.);
    return normalize(n);
}
vec3 placeAt(vec2 p, float depth) { // p in pixels of the frame
    vec2 q = (p - aim.xy) / eye.w;
    return eye.xyz + (ahead.xyz + right.xyz * q.x - up.xyz * q.y) * size.z / depth;
}
#if defined(EDGE)
// Where a stroke starts: on the closer side of a step in depth, or of a fold. Red and green: twice the half
// width of the one and of the other in samples, over 16.
layout(local_size_x = 8, local_size_y = 8) in;
layout(rgba8, binding = 0) writeonly uniform image2D dest;
layout(location = 0) uniform float line; // width in metres
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = imageSize(dest);
    if (any(greaterThanEqual(p, extent)))
        return;
    float z = sampled(depths, p).r;
    vec2 mark = vec2(0.);
    float weight = sampled(pens, p).r * 4.;
    if (z > 0. && weight > 0.) {
        vec3 a = placeAt(spot(p), z);
        vec4 n = sampled(shapes, p);
        vec3 smooth_ = unfold(n.xy), flat_ = unfold(n.zw);
        float away = size.z / z;
        for (int i = 0; i < 4; ++i) {
            ivec2 q = p + ivec2(i == 0 ? 1 : i == 1 ? -1 : 0, i == 2 ? 1 : i == 3 ? -1 : 0);
            if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, extent)))
                continue;
            float y = sampled(depths, q).r;
            if (y <= 0.) {
                mark.x = 1.;
                continue;
            }
            bool closer = z > y || (z == y && (i & 1) == 0);
            if (!closer)
                continue;
            vec3 d = placeAt(spot(q), y) - a;
            vec4 m = sampled(shapes, q);
            float step_ = min(abs(dot(d, flat_)), abs(dot(d, unfold(m.zw))));
            if (step_ > .018 + .006 * away)
                mark.x = 1.;
            else if (dot(smooth_, unfold(m.xy)) < .82)
                mark.y = 1.;
        }
        float wide = line * max(.3, weight) * 2. * eye.w / away;
        mark *= clamp(wide * vec2(1.25, .8), vec2(1.1), 7.2 * size.w * vec2(1.25, .8));
    }
    imageStore(dest, p, vec4(mark / 16., 0., 0.));
}
#elif defined(NEAREST)
// The closest stroke in the same row: its distance and its width, for both kinds.
layout(local_size_x = 8, local_size_y = 8) in;
layout(rgba8, binding = 0) writeonly uniform image2D dest;
layout(binding = 3) uniform sampler2D marks;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), extent = imageSize(dest);
    if (any(greaterThanEqual(p, extent)))
        return;
    vec4 o = vec4(1., 0., 1., 0.);
    for (int i = 0; i <= 10; ++i)
        for (int j = i == 0 ? 1 : -1; j < 2; j += 2) {
            vec2 m = texelFetch(marks, ivec2(clamp(p.x + i * j, 0, extent.x - 1), p.y), 0).rg;
            if (m.x > 0. && o.x == 1.)
                o.xy = vec2(float(i) / 255., m.x);
            if (m.y > 0. && o.z == 1.)
                o.zw = vec2(float(i) / 255., m.y);
        }
    imageStore(dest, p, o);
}
#elif defined(FRONT)
// What of the finished set stands before the figures. First the share of each pixel, while the depths are
// still there, and in the end its colours.
layout(local_size_x = 8, local_size_y = 8) in;
layout(rgba16f, binding = 0) uniform image2D before;
layout(location = 0) uniform int kind; // 0 share, 1 colours, 2 share of a set without bodies
layout(binding = 3) uniform sampler2D seen;
layout(binding = 4) uniform sampler2D near; // see ink_near.glsl
layout(binding = 5) uniform sampler2D behind;
layout(binding = 6) uniform sampler2D cards;
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(p, imageSize(before))))
        return;
    float share = 0.;
    if (kind != 1) {
        float around = texelFetch(near, p, 0).r, card = texelFetch(cards, p, 0).r;
        for (int i = 0; i < 4 && around > 0.; ++i) {
            ivec2 q = 2 * p + ivec2(i & 1, i >> 1);
            vec2 s = texelFetch(seen, q, 0).rg;
            float z = kind == 2 ? card : max(card, sampled(depths, q).r);
            share += z > 0. && 1. / (size.z / z + .03) >= (s.x > 0. ? s.y : around) ? .25 : 0.;
        }
        imageStore(before, p, vec4(0., 0., 0., share));
    } else {
        share = imageLoad(before, p).a;
        if (share > 0.)
            imageStore(before, p, vec4(texelFetch(behind, p, 0).rgb * share, share));
    }
}
#else
// The finished set: the light of the lamps on the cards, and the bodies between them.
#ifdef VERTEX_PASS
void main() { gl_Position = vec4(gl_VertexID == 1 ? 3. : -1., gl_VertexID == 2 ? 3. : -1., 0., 1.); }
#else
struct Lamp {
    vec4 at;    // place, reach in metres
    vec4 color; // its strength is the fourth
    vec4 way;   // of a cone, cosine of its rim
    vec4 low;   // cosine where the cone is full, three borders of a box
    vec4 high;  // the other three, 1 when there is a box
    vec4 gate;  // see InkRoom::shades
};
layout(std430, binding = 11) readonly buffer Lamps { Lamp lamps[]; };
layout(std430, binding = 12) readonly buffer Shades { vec4 shades[]; };
layout(location = 0) uniform vec4 ambient;  // colour, number of lamps
layout(location = 1) uniform vec4 wallLow;  // lowest corner of the room, 1 when it has walls
layout(location = 2) uniform vec4 wallHigh; // highest corner, where bright paint starts to bend towards white
layout(location = 3) uniform vec4 pen;      // colour of the strokes, 1 when there are bodies
layout(location = 4) uniform vec4 fog;      // colour, metres until it is thick
layout(location = 5) uniform vec4 glows;    // from this brightness and height on a card shines itself; metres without fog; 1 when lamps reach the set
layout(location = 6) uniform vec4 veil;     // colour and metres of the fog on bodies alone
layout(location = 7) uniform vec4 more;     // metres without that fog, grain, how much of a ghost shows
layout(location = 8) uniform vec2 turned;   // 1 when the set stands upside down below this height
layout(location = 9) uniform vec4 open_;    // see InkRoom::open, 1 for an alley
layout(location = 10) uniform vec3 street;
// Back from the reflection to the place itself.
vec3 upright(vec3 w) { return turned.y > 0. ? vec3(w.xy, 2. * turned.x - w.z) : w; }
vec3 bend(vec3 c, float from) {
    float m = max(c.r, max(c.g, c.b));
    return m > from ? c * (from + (1. - from) * (1. - exp((from - m) / (1. - from)))) / m : c;
}
// What posts, an opening in a wall or the windows of a carriage leave of the light of a lamp.
float through(Lamp l, vec3 w, float m) {
    int first = int(l.gate.x);
    if (l.gate.w > 0.) {
        vec4 a = shades[first], b = shades[first + 1], c = shades[first + 2];
        float deep = max(0., w.y - a.z), u = a.x - w.x, soft = .06 + .055 * deep, open = 0.;
        for (int i = 0; i < int(a.w); ++i) {
            vec2 q = shades[first + 3 + i].xy;
            open = max(open, clamp((u - q.x) / soft + .5, 0., 1.) * clamp((q.y - u) / soft + .5, 0., 1.));
        }
        soft *= 1.6;
        open *= clamp((w.z - b.x + b.z * deep) / soft + .5, 0., 1.) * clamp((b.y - b.w * deep - w.z) / soft + .5, 0., 1.);
        return l.color.w * clamp((w.y - a.y) / .3, 0., 1.) * (.12 * clamp(1. - abs(u - c.x) / c.y, 0., 1.) + .88 * open) /
               (1. + .05 * deep * deep);
    }
    vec2 d = w.xy - l.at.xy;
    float far_ = max(dot(d, d), 1e-6);
    int posts = int(l.gate.y);
    for (int i = 0; i < posts; ++i) {
        vec4 post = shades[first + i];
        vec2 c = post.xy - l.at.xy;
        float t = dot(d, c) / far_;
        if (t > 0. && t < .985)
            m *= .06 + .94 * clamp((abs(d.x * c.y - d.y * c.x) / sqrt(far_) - post.z) / (post.w * (1. + 2. * max(0., 1. / max(t, .05) - 1.))), 0., 1.);
    }
    if (l.gate.z > 0.) {
        vec4 wall = shades[first + posts];
        float y = l.at.y + (wall.x - l.at.x) / max(w.x - l.at.x, 1e-3) * d.y;
        m *= w.x > wall.x + .05 ? clamp((wall.y - y) / wall.z + .5, 0., 1.) : w.x > wall.x - .05 ? 0. : 1.;
    }
    return m;
}
// The light that reaches a place, and the part of it that a surface turned like n takes as its tone.
vec3 light(vec3 w, vec3 n, out float tone) {
    vec3 sum = ambient.rgb;
    float whole = .05, taken = .05 * (.5 + .5 * n.z);
    for (int i = 0; i < int(ambient.w); ++i) {
        Lamp l = lamps[i];
        vec3 d = l.at.xyz - w;
        float r2 = dot(d, d), r = sqrt(r2) + 1e-6, u = r2 / (l.at.w * l.at.w), m = l.color.w / (1. + 2.2 * u + 2.8 * u * u);
        if (l.low.x > 0.) {
            float q = clamp((-dot(d, l.way.xyz) / r - l.way.w) / max(1e-6, l.low.x - l.way.w), 0., 1.);
            m *= .06 + .94 * q * q * (3. - 2. * q);
        }
        float open = 1., inside = 1.;
        if (l.high.w > 0.) {
            vec3 a = vec3(l.low.y, l.low.w, l.high.y), b = vec3(l.low.z, l.high.x, l.high.z);
            vec3 soft = clamp((w - a) / .06 + .5, 0., 1.) * clamp((b - w) / .06 + .5, 0., 1.);
            open = soft.x * soft.y * soft.z;
            inside = all(greaterThan(w, a)) && all(lessThan(w, b)) ? 1. : 0.;
        }
        sum += (l.gate.y + l.gate.z + l.gate.w > 0. ? through(l, w, m) : m) * open * l.color.rgb;
        m *= inside * (l.color.r + l.color.g + l.color.b) / 3.;
        whole += m;
        taken += m * clamp(.3 + .7 * dot(n, d) / r, 0., 1.);
    }
    float c = clamp((taken / whole - .1) / .75, 0., 1.), steps = 0.;
    for (int i = 0; i < 2; ++i) {
        float z = clamp((c - (i == 0 ? .30 : .62)) / .07 + .5, 0., 1.);
        steps += z * z * (3. - 2. * z);
    }
    tone = .46 + .27 * steps + .1 * c;
    return sum;
}
bool indoors(vec3 w) {
    return wallLow.w < .5 || (all(greaterThan(w, wallLow.xyz - .02)) && all(lessThan(w, wallHigh.xyz + .02)));
}
vec3 lit(vec3 paint, vec3 w, vec3 light_, float own, float away) {
    vec3 c = paint;
    if (glows.w > .5) {
        light_ = mix(light_, max(light_, vec3(1.)), own);
        if (open_.w > .5) {
            float near_ = w.x > open_.z ? clamp((open_.y - w.x) / (open_.y - open_.x), 0., 1.) : 0.;
            light_ = mix(mix(street, vec3(1.), near_), light_, near_);
        }
        if (indoors(w))
            c *= light_;
        c = bend(c, wallHigh.w);
    }
    if (fog.w > 0.)
        c = mix(c, fog.rgb, (1. - exp(-max(0., away - glows.z) / fog.w)) * (1. - .55 * own));
    return c;
}
#ifdef SHADE
float normalCdf(float x) { return .5 + .5 * tanh(x * (.7979 + .0714 * x * x)); }
layout(local_size_x = 8, local_size_y = 8) in;
layout(rgba8, binding = 0) writeonly uniform image2D dest;
layout(binding = 3) uniform sampler2D strokes;
layout(binding = 4) uniform sampler2DMS paints;
layout(binding = 7) uniform sampler2D noise;
// Colour of each sample. Alpha is 1 where a body is, and a half where it shines by itself.
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(2 * p, imageSize(dest))))
        return;
    float z[4], low = 1e9, high = 0.;
    vec4 paint[4];
    for (int i = 0; i < 4; ++i) {
        ivec2 q = 2 * p + ivec2(i & 1, i >> 1);
        z[i] = sampled(depths, q).r;
        paint[i] = sampled(paints, q);
        low = min(low, z[i]);
        high = max(high, z[i]);
    }
    // One light serves the four samples of a pixel unless a border runs through them.
    bool calm = low > .988 * high && distance(paint[0], paint[3]) + distance(paint[1], paint[2]) < .02, first = true;
    float tone = 1.;
    vec3 there = vec3(1.), n0 = vec3(0.);
    for (int i = 0; i < 4; ++i) {
        ivec2 q = 2 * p + ivec2(i & 1, i >> 1);
        if (z[i] <= 0.) {
            imageStore(dest, q, vec4(0.));
            continue;
        }
        vec3 w = upright(placeAt(spot(q), z[i]));
        float away = size.z / z[i], own = paint[i].a > .5 ? 1. : 0.;
        vec3 n = unfold(sampled(shapes, q).xy);
        n.z = turned.y > 0. ? -n.z : n.z;
        if (!calm || first || dot(n, n0) < .995)
            there = light(w, n, tone);
        first = false;
        n0 = n;
        vec3 c = paint[i].rgb;
        if (own < .5) {
            vec3 a = abs(n);
            vec2 at = a.z > a.x && a.z > a.y ? w.xy : a.x > a.y ? w.zy : w.zx;
            c *= tone * (1. + .085 * more.y * sampled(pens, q).g * texelFetch(noise, ivec2(floor(at * 190.)) & 511, 0).r);
        }
        if (veil.w > 0.)
            c = mix(c, veil.rgb, 1. - exp(-max(0., away - more.x) / veil.w));
        // The closest stroke of both kinds, softened a little as if it had been drawn with a brush.
        vec4 best = vec4(1e9, 0., 1e9, 0.);
        for (int y = -10; y <= 10; ++y) {
            vec4 m = texelFetch(strokes, ivec2(q.x, clamp(q.y + y, 0, 2 * int(size.y) - 1)), 0);
            vec2 d = m.xz * 255.;
            d = d * d + float(y * y);
            if (m.x < 1. && d.x < best.x)
                best.xy = vec2(d.x, m.y * 16.);
            if (m.z < 1. && d.y < best.z)
                best.zw = vec2(d.y, m.w * 16.);
        }
        float sigma = 1.1 * size.w, firm = clamp(2. * eye.w / away * .05, .3, 1.);
        for (int kind = 1; kind >= 0; --kind) {
            float d = sqrt(kind == 0 ? best.x : best.z), b = kind == 0 ? best.y : best.w;
            if (b > 0.)
                c = mix(c, pen.rgb, (normalCdf((.5 * b - d) / sigma) - normalCdf((-.5 * b - d) / sigma)) * (kind == 0 ? .92 : .62) * firm);
        }
        imageStore(dest, q, vec4(own > .5 || more.z > 0. ? c : lit(c, w, there, 0., away), own > .5 ? .5 : 1.));
    }
}
#else
layout(binding = 3) uniform sampler2D samples; // the bodies in the light, see SHADE
layout(binding = 5) uniform sampler2D behind;
layout(binding = 6) uniform sampler2D cards;
layout(location = 0) out vec4 color;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 card = texelFetch(behind, p, 0);
    float far_ = texelFetch(cards, p, 0).r, unused;
    vec3 back = card.rgb;
    if (far_ > 0. && more.z == 0.) {
        vec3 w = upright(placeAt(vec2(p) + .5, far_)), c = card.rgb / max(card.a, 1e-4);
        float own = glows.x > 0. && abs(w.z) > glows.y ? clamp((max(c.r, max(c.g, c.b)) - glows.x) / .12, 0., 1.) : 0.;
        back = lit(c, w, light(w, vec3(0., 0., 1.), unused), own, size.z / far_) * card.a;
    } else if (more.z == 0. && glows.w > .5)
        back = bend(back, wallHigh.w); // the sky
    vec3 sum = vec3(0.);
    float count = 0., near_ = 0.;
    if (pen.w > .5) {
        // A little wider than the pixel, so that an edge walks instead of jumping when the camera creeps.
        const float weight[4] = float[](.0841, .4159, .4159, .0841);
        ivec2 last = 2 * ivec2(size.xy) - 1;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                vec4 s = texelFetch(samples, clamp(2 * p + ivec2(x, y) - 1, ivec2(0), last), 0);
                float k = weight[x] * weight[y] * (s.a > 0. ? 1. : 0.);
                sum += k * s.rgb;
                count += k;
            }
        for (int i = 0; i < 4; ++i)
            near_ = max(near_, texelFetch(depths, p, i).r);
    }
    vec3 c = back * (1. - count) + sum;
    float cover = card.a * (1. - count) + count;
    if (more.z > 0.) { // a ghost: the set shows through, and what is left of the body shines
        if (count == 0.)
            discard;
        c = mix(card.rgb, 1. - (1. - clamp(card.rgb, 0., 1.)) * (1. - .55 * sum / count), more.z * count);
        cover = card.a;
        near_ = 0.;
    }
    color = vec4(c, cover);
    gl_FragDepth = count > .5 ? max(near_, far_) : far_;
}
#endif
#endif
#endif
#endif
