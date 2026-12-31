// SPDX-License-Identifier: MIT
// Approximate area-light visibility from the nearest blocker. Compare
// actual depths before filtering. The shadow map uses reversed depth.
#ifdef HYBRID_MAPS
layout(binding = 14) uniform sampler2DArray shadowAtlas;
layout(location = 11) uniform vec4 sphere;
float blocker(int layer, vec2 uv, bool distant) {
    ivec2 dim = textureSize(shadowAtlas, 0).xy;
    // Point maps project an extra 12.5% around each face. Retain the
    // texel density of the nominal face and its axial depth metric.
    vec2 p = distant ? uv : uv * .8 + .1;
    ivec2 texel = clamp(ivec2(p * vec2(dim)), ivec2(0), dim - 1);
    float z = texelFetch(shadowAtlas, ivec3(texel, layer), 0).r;
    if (z <= 0.) return INF;
    return distant ? (1. - z) * 2. * sphere.w : .0001 / z;
}

float mapVisibility(int index, vec3 point, vec3 normal, float radius, vec2 randomXY) {
    vec4 l = light[index].pos;
    bool distant = l.w < 0.;
    float res = float(textureSize(shadowAtlas, 0).x);
    if (!distant) res *= .8;
    float receiver, scale;
    vec2 uv;
    int layer = 6 * index;
    float cosine;
    // Each offset sees the local receiver plane at a different depth.
    // Test against that depth so a tilted surface cannot shadow itself.
    vec2 gradient;
    if (distant) {
        vec3 n = normalize(l.xyz);
        mat3 axes = basis(n);
        vec3 local = transpose(axes) * (point - sphere.xyz);
        scale = sphere.w;
        uv = .5 + .5 * local.xy / scale;
        receiver = scale - local.z;
        cosine = abs(dot(n, normal));
        float a = dot(n,normal);
        gradient = 2. * scale * vec2(dot(axes[0],normal),dot(axes[1],normal)) /
                   (a < 0. ? min(a,-.08) : max(a,.08));
    } else {
        vec3 delta = point - l.xyz;
        vec3 mag = abs(delta);
        int k = mag.x > mag.y ? (mag.x > mag.z ? 0 : 2) : (mag.y > mag.z ? 1 : 2);
        layer += 2*k + (delta[k] < 0. ? 1 : 0);
        scale = receiver = max(.0001, mag[k]);
        vec2 st = k == 0 ? delta.yz : k == 1 ? delta.zx : delta.xy;
        uv = .5 + .5 * st / scale;
        cosine = abs(dot(normal,normalize(delta)));
        vec2 ns = k == 0 ? normal.yz : k == 1 ? normal.zx : normal.xy;
        float a = dot(normal,delta) / scale;
        gradient = (-2. * scale) * ns / (a < 0. ? min(a,-.08) : max(a,.08));
    }
    float bias = max(.00045, (1.6 - 1.15 * cosine) * (2. * scale / res));
    float z = receiver - bias;
    float centre = blocker(layer, uv, distant);
    float hit = centre < z ? 1. : 0.;
#if defined(PASS_GLOSS) && defined(EXPOSURE_CACHE)
    // Only the light evaluated inside a secondary reflection uses this
    // single-tap approximation. The visible surface still integrates PCSS.
    return 1. - hit;
#else
    if (radius <= 0.) return 1. - hit;
    // Search at four rotated offsets. Bound the filter footprint to keep
    // adjacent cube faces and disconnected geometry from sharing shadows.
    float source = distant ? radius / 500. : min(.45, radius / scale);
    float angle = 6.283185307 * randomXY.x;
    vec2 q = vec2(cos(angle),sin(angle));
    float search = clamp(.09 * source, 1. / res, .027);
    float sum = hit * centre, count = hit;
    const int blockers = 4, testCount = 8;
    for (int j = 0; j < blockers; ++j) {
        float d = blocker(layer, uv + q * search, distant);
        float bias2 = dot(gradient,q)*search;
        float plane = distant ? receiver+bias2 : receiver/(1.-clamp(bias2/receiver,-.3,.3));
        if (d < plane - bias) { sum += d; count += 1.; }
        q = vec2(-q.y,q.x);
    }
    if (count < .5) return 1.;
    float mean = sum / count;
    float softness = (receiver - mean) / max(.0001, distant ? scale : mean);
    float penumbra = clamp(.50 * source * softness, .62 / res, .095);
    float visible = 0.;
    for (int j = 0; j < testCount; ++j) {
        float r = sqrt((float(j) + randomXY.y) / float(testCount));
        float d = blocker(layer, uv + q * penumbra * r, distant);
        float bias2 = dot(gradient,q)*penumbra*r;
        float plane = distant ? receiver+bias2 : receiver/(1.-clamp(bias2/receiver,-.3,.3));
        visible += d >= plane - bias ? 1. : 0.;
        q = mat2(-.737368879,.675490294,-.675490294,-.737368879) * q;
    }
    return visible / float(testCount);
#endif
}

#if defined(PASS_DIRECT) && defined(FILM_LOOK)
// Screen-space contact shadow: a short march towards the lamp through this
// phase's own depth buffer, where the map's bias loses the touch.
float contactShadow(vec3 p, vec3 g, vec3 wi, float reach, float jitter) {
    ivec2 size = textureSize(visibility, 0);
    vec3 X = lens[1].xyz, Yv = lens[2].xyz, Z = lens[3].xyz;
    vec3 dp = lens[2].w * (X * sensor.z + Yv * sensor.w * .8);
    vec3 o = lens[0].xyz + dp;
    float F = max(.01, lens[1].w), k = lens[0].w / 36.;
    float z0 = dot(p - o, Z);
    float pixel = z0 / (k * float(size.x));
    float len = clamp(reach, 6. * pixel, min(.09, 48. * pixel));
    vec3 start = p + g * (1.5 * pixel);
    const int steps = 7;
    for (int i = 0; i < steps; ++i) {
        float f = (float(i) + jitter) / float(steps);
        vec3 q = start + wi * (len * f * f + 1.2 * pixel);
        vec3 v = q - o;
        float zq = dot(v, Z);
        if (zq <= .01) return 1.;
        vec3 rd = v / zq;
        vec2 uv = vec2(dot(rd, X) + dot(dp, X) / F, -(dot(rd, Yv) + dot(dp, Yv) / F)) * k;
        vec2 pix = uv * float(size.x) + .5 * vec2(size) - sensor.xy;
        ivec2 at = ivec2(floor(pix));
        if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, size))) return 1.;
        vec4 hit = texelFetch(visibility, at, 0);
        if (hit.z == 0.) continue;
        float zs = hit.w;
        float gap = zq - zs;
        // In front of the ray by more than a pixel, but not a distant wall.
        if (gap > 1.5 * pixel + .002 * zq && gap < .035 + 4. * pixel) return 0.;
    }
    return 1.;
}
#endif
// Match Forge's area-light lobe. Here all lights are integrated explicitly
// rather than randomly picking a light to be tested by one BVH shadow ray.
vec3 mappedDirect(vec3 p, vec3 v, Surf s, vec2 xi) {
    vec3 n = s.n, refl = reflect(-v, n);
    float nv = max(dot(n,v), .002);
    vec3 F = mix(vec3(.042), s.albedo, s.metal);
    vec3 result = vec3(0);
    int nl = int(lens[8].z);
#ifdef FORGE_COUNT_RAYS
    lamps += uint(nl);
#endif
#if defined(PASS_DIRECT) && defined(FILM_LOOK)
    // One contact march per pixel, towards the lamp that matters most here.
    vec3 keyC = vec3(0.), keyW = vec3(0.);
    float keyV = 0., keyR = 0., keyWeight = 0.;
    int keyI = -1;
#endif
    for (int i = 0; i < nl; i++) {
        Light l = light[i];
        vec3 axis = l.pos.xyz - p;
        bool isSun = l.pos.w < 0.;
        float power = max(l.flux.a, .0);
        float r = length(axis);
        if (isSun) {
            r = 500.;
            axis = l.pos.xyz * r;
        }
        if (r <= 1e-8)
            continue;
        float radius = isSun ? -l.pos.w * r : l.pos.w;
        vec3 wi = axis / r;
        float nlm = dot(n, wi);
        if (nlm <= -.35 || power == 0.)
            continue;
        vec3 off = dot(axis, refl) * refl - axis;
        vec3 spot = axis + off * min(radius / (length(off) + .0001), 1.);
        vec3 spd = dot(spot, spot) > 1e-14 ? normalize(spot) : wi;
        vec3 halfdir = dot(v + spd, v + spd) > 1e-14 ? normalize(v + spd) : n;
        float nh = sat(dot(n, halfdir)), lh = sat(dot(spd, halfdir)), snl = sat(dot(n, spd));
        float a = s.rough * s.rough;
        float a1 = clamp(a + .54 * radius / r, .02, 1.);
        float den = sq(1. + nh * nh * (a * a - 1.));
        float k = a * .5;
        float level = (a * a) / (PI * den + .0000001) * sq(a / a1);
        vec3 sp = fresnel(F, lh) * level * snl / (4. * mix(nv, 1., k) * mix(snl, 1., k) + .00001);
        float nlD = max(nlm, 0.);
        if (s.type == 4.)
            nlD = .83 * max(nlm + .32, 0.);
        vec3 df = (1. - s.metal) * s.albedo * (nlD / PI);
#ifdef FILM_LOOK
        if (s.type == 4.)
            df = (1. - s.metal) * s.albedo * (skinWrap(nlm) / PI);
        if (s.type == 4. && filmLight.z > 0.) {
            float t = .30 * .30, t1 = clamp(t + .54 * radius / r, .02, 1.);
            float dt = sq(1. + nh * nh * (t * t - 1.));
            vec3 oil = fresnel(vec3(.028), lh) * ((t * t) / (PI * dt + .0000001) * sq(t / t1)) * snl /
                       (4. * mix(nv, 1., t * .5) * mix(snl, 1., t * .5) + .00001);
            sp = mix(sp, .72 * sp + .30 * oil, filmLight.z);
        }
#endif
#ifdef MATERIAL_DETAIL
        // Charlie fabric sheen with Neubelt visibility for grazing light.
        if ((s.type == 10. || s.type == 11.) && nlD > .0) {
            float power0 = s.type == 11. ? 4.67 : 2.22;
            float sheen = (2. + power0) * pow(max(0., 1. - nh * nh), .5 * power0) * .15915494;
            float vis = nlD / (4. * (nlD + nv - nlD * nv) + .00003);
            vec3 tint = .036 + sqrt(max(s.albedo, vec3(.0))) * .316;
            sp += sheen * vis * tint * (1. - s.metal) * (s.type == 11. ? 1.45 : 1.);
        }
#endif
        float fall = isSun ? 1. : 1. / (dot(axis, axis) + radius * radius + .0001);
        if (l.r.w != 0.)
            fall *= lampCone(l, wi);
        vec3 c = (df + sp) * l.flux.rgb * power * fall;
        float wt = lumin(c);
        if (wt <= 1e-6)
            continue;
#ifdef FORGE_COUNT_RAYS
        ++weighted;
#endif
        float vis = mapVisibility(i, p, s.g, radius, fract(xi + vec2(.618, .415) * float(i)));
#if defined(PASS_DIRECT) && defined(FILM_LOOK)
        if (filmLight.y > 0. && vis > .02 && nlm > -.05 && !isSun && wt * vis > keyWeight) {
            keyWeight = wt * vis;
            keyC = c;
            keyV = vis;
            keyW = wi;
            keyR = radius;
            keyI = i;
        }
#endif
#ifdef FILM_LOOK
        if (s.type == 4.) {
            result += c * skinShadow(vis);
            continue;
        }
#endif
        result += c * mix(s.type == 4. ? .14 : .015, 1., vis);
    }
#if defined(PASS_DIRECT) && defined(FILM_LOOK)
    if (keyI >= 0) {
        float touch = mix(1., contactShadow(p, s.g, keyW, .35 * keyR + .02, fract(xi.y + .37)), filmLight.y);
        if (touch < 1.) {
#ifdef FILM_LOOK
            if (s.type == 4.)
                result += keyC * (skinShadow(keyV * touch) - skinShadow(keyV));
            else
#endif
            result += keyC * ((1. - .015) * keyV * (touch - 1.));
        }
    }
#endif
    return result;
}
#endif
