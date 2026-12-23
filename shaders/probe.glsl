// SPDX-License-Identifier: MIT
// Image control: trace the camera and direct shadow rays without using a
// visibility buffer or tracing glossy paths. Keep shutter and lens samples.
vec3 trace(vec3 o, vec3 d, float px, vec2 lensSample, vec2 sunSample, out vec4 geom, out vec4 albedo) {
    vec3 col = vec3(0.), weight = vec3(1.);
    geom = vec4(0, 0, 0, 512);
    albedo = vec4(1, 1, 1, 0);
    bool primary = true;
    float distanceTraveled = 0.;
    for (int k = 0; k < 7; k++) {
#ifdef FORGE_COUNT_RAYS
        if (k == 0)
            ++primaryRays;
        else
            ++continuations;
#endif
        Hit h = Hit(INF, -1, false, vec2(0));
        if (moving > 0)
            walk(o, d, true, false, h);
        walk(o, d, false, false, h);
        if (h.i < 0) {
            col += weight * atmosphere(d);
            break;
        }
        distanceTraveled += h.t;
        vec3 p = o + h.t * d;
        float cone = max(.00001, distanceTraveled * px);
#ifdef FORGE_COUNT_RAYS
        ++surfaces;
#endif
        Surf m = surface(p, d, h, cone, true);
        if (m.trans >= .999) {
            if (m.type == 9.)
                col += weight * m.emit;
            o = p + d * .00029;
            continue;
        }
        float nv = max(dot(-d, m.n), .0001);
        if (primary) {
            float vis = exp(-lens[4].a * distanceTraveled);
            float phase = max(.0, dot(lens[11].xyz, d));
            vec3 haze = lens[6].rgb * (.78 + .22 * sat(.5 + d.z));
            if (lens[11].w > 0.)
                haze += lens[11].w * lens[12].rgb * (.24 * pow(phase, 12.) + .79 * pow(phase, 55.));
            col += haze * (1. - vis);
            weight *= vis;
            float coc = lens[2].w * abs(1. / distanceTraveled - 1. / lens[1].w) / px;
            geom = vec4(m.n, distanceTraveled);
            albedo = vec4(clamp(sqrt(m.albedo + .038) * .86 + .11, vec3(.18), vec3(1)), min(40., coc));
            if (peak(m.emit) > .08 || m.trans > .01)
                albedo.rgb = vec3(1.);
            primary = false;
        }
        col += weight * m.emit;
        if (m.type == 1. || m.type == 8.)
            break;
        vec3 key = direct(p, -d, m, sunSample);
        vec3 fill = (m.albedo * (.99 - .63 * m.metal)) * mix(lens[10].rgb, lens[9].rgb, m.n.z * .45 + .55);
        vec3 f = fresnel(mix(vec3(.04), m.albedo, m.metal), nv);
        vec3 diffuse = m.albedo * (1. - m.metal) * (1. - f) * bounceLight(p, m.n);
        col += weight * (key + fill + diffuse);
        break;
    }
    return max(col, vec3(0));
}
layout(r32ui, binding = 4) uniform uimage2D faults;
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy) + ivec2(0, originRow);
    ivec2 sz = imageSize(accum);
    if (any(greaterThanEqual(ip, sz)))
        return;
    ivec2 pixel = ip;
    uint id = uint(pixel.x + pixel.y * sz.x);
    vec4 sum = firstSample == 0 ? vec4(0) : imageLoad(accum, ip);
#ifdef GUIDE_FILTER
    vec4 gn = firstSample == 0 ? vec4(0) : imageLoad(ndBuffer, ip);
    vec4 ga = firstSample == 0 ? vec4(0) : imageLoad(albedoBuffer, ip);
#endif
    for (int sampleIndex = firstSample; sampleIndex < endSample; sampleIndex++) {
        seed = hash(id * 25567u + 123u);
        float si = float(sampleIndex);
        vec2 freq = square(), f2 = square(), f3 = square(), f4 = square();
        vec2 jitter = fract(freq + vec2(.754877666, .56984029) * si);
        vec2 ap = concentric(fract(f2 + vec2(.528957, .731067) * si));
        vec2 xi = fract(f3 + vec2(.618033989, .41421356) * si);
        vec2 lt = fract(f4 + vec2(.38839, .659389) * si);
        if (sampleIndex == 0) {
            jitter = vec2(.5);
            ap = vec2(0);
        }
#ifdef LATIN_SAMPLING
        seqMat = fract(square() + si * vec2(.324717957244746, .4655712318768));
#endif
        seed = hash(seed + uint(sampleIndex) * 98377u);
        vec2 q = (vec2(pixel) + jitter - .5 * vec2(sz)) / float(sz.x);
        q.y = -q.y;
        float px = 36. / lens[0].w / float(sz.x);
        vec3 ori = lens[0].xyz, X = lens[1].xyz, Y = lens[2].xyz, Z = lens[3].xyz;
        vec3 rd = Z + (X * q.x + Y * q.y) * (36. / lens[0].w);
        vec3 dp = lens[2].w * (X * ap.x + Y * ap.y * .8);
        vec4 nd, alb;
        vec3 c = trace(ori + dp, normalize(rd - dp / max(.01, lens[1].w)), px, xi, lt, nd, alb);
        bool bad = any(isnan(c)) || any(isinf(c)) || any(isnan(nd)) || any(isinf(nd)) || any(isnan(alb)) ||
                   any(isinf(alb));
        if (bad) {
            imageAtomicAdd(faults, ivec2(0), 1u);
            c = vec3(0);
            nd = vec4(0, 0, 0, 512);
            alb = vec4(1, 1, 1, 0);
        }
        nd.w = min(nd.w, 65504.);
        c *= min(1., 27. / max(.0001, peak(c)));
#ifdef GUIDE_FILTER
        // Normals and linear albedo use the same shutter, lens and spatial filter as radiance.
        // Depth and circle of confusion are referenced to the central sample by design.
        if (sampleIndex == 0) {
            gn.w = nd.w;
            ga.w = alb.w;
        }
        gn.xyz += nd.xyz;
        ga.xyz += alb.xyz * alb.xyz;
#else
        if (sampleIndex == 0) {
            imageStore(ndBuffer, ip, nd);
            imageStore(albedoBuffer, ip, alb);
        }
#endif

        float y = lumin(c);
        sum += vec4(c, y * y);
    }
#ifdef GUIDE_FILTER
    if (endSample == spp) {
        gn.xyz = clamp(gn.xyz / float(spp), vec3(-1.), vec3(1.));
        ga.xyz = sqrt(clamp(ga.xyz / float(spp), vec3(.0), vec3(1.)));
    }
    imageStore(ndBuffer, ip, gn);
    imageStore(albedoBuffer, ip, ga);
#endif
#ifdef FORGE_COUNT_RAYS
    commitCounts();
#endif
    imageStore(accum, ip, sum);
}
