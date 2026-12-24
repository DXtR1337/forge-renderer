vec3 trace(vec3 o, vec3 d, float px, vec2 lensSample, vec2 sunSample, out vec4 geom, out vec4 albedo) {
    vec3 col = vec3(0.), weight = vec3(1.);
    geom = vec4(0, 0, 0, 512);
    albedo = vec4(1, 1, 1, 0);
    bool primary = true;
    bool underVisor = false;
    float distanceTraveled = 0.;
    int spec = 0;
    int depth = 0;
#ifdef HORIZON
    bool lensed = false;
#endif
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
#ifdef STATIC_PREPASS
        if (k != 0 || !knownStatic(o, d, h))
            walk(o, d, false, false, h);
#else
        walk(o, d, false, false, h);
#endif
#ifdef HORIZON
        if (!lensed && (depth == 0 || (spec > 0 && depth == 1))) {
            if (bend(o, d, h.t, col, weight, distanceTraveled, geom, albedo, primary)) {
                lensed = true;
                if (peak(weight) < .008)
                    break;
                continue;
            }
        }
#endif
        if (underVisor && h.t > .42) {
            // Opaque inner lining behind the illuminated hourglass.
            col += weight * vec3(.009, .014, .028);
            break;
        }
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
        Surf m = surface(p, d, h, cone, depth < 2);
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
        vec3 glow = m.emit;
        if (depth > 0)
            glow = min(glow, vec3(spec == 0 ? 1.8 : 6.));
        col += weight * glow;
#ifdef FORGE_NEGATIVE
        contributionGlow += weight * glow;
#endif
        if (m.type == 1. || m.type == 8.)
            break;
        if (m.trans > 0.) {
            if (m.type == 3.) {
                vec3 r = reflect(d, m.n);
                bool visor = m.metal > .61;
                float fres = (visor ? .105 : .072) + .837 * pow5(1. - nv);
                vec3 lightOnGlass = direct(p, -d, m, sunSample);
                col += weight * (atmosphere(r) * fres * .122 + lightOnGlass * .59);
#ifdef FORGE_NEGATIVE
                recordLamp(weight * (lightOnGlass * .59));
#endif
                float choice = clamp(.53 * fres + .102, .105, .758);
#ifdef LATIN_SAMPLING
                float bsdfSelector = (k == 0 ? seqMat.x : rn());
#else
                float bsdfSelector = rn();
#endif
                if (k < 4 && bsdfSelector < choice) {
                    weight *= vec3(.731, .833, .967) * (fres / choice);
                    d = normalize(r + basis(r) * vec3(concentric(square()) * .009, 0.));
                    o = p + .00032 * m.g;
                    spec++;
                    depth++;
                    continue;
                }
                if (visor && underVisor)
                    break;
                underVisor = underVisor || visor;
                weight *= (visor ? vec3(.578, .587, .675) : vec3(.871, .857, .937)) * (1. - fres) /
                          (k < 4 ? 1. - choice : 1.);
                d = normalize(mix(d, -m.n, .012));
            } else if (m.type == 7.) {
                vec3 lightOnGlass = direct(p, -d, m, sunSample);
                col += weight * (.144 * atmosphere(reflect(d, m.n)) + lightOnGlass * .45);
#ifdef FORGE_NEGATIVE
                recordLamp(weight * (lightOnGlass * .45));
#endif
                vec3 rd = refract(d, m.n, dot(d, m.n) < 0. ? .81 : 1.23);
                d = dot(rd, rd) > .1 ? rd : reflect(d, m.n);
                weight *= vec3(.53, .96, .78);
            }
            o = p + .00038 * d;
            if (peak(weight) < .04)
                break;
            continue;
        }
        vec3 key = direct(p, -d, m, depth == 0 ? sunSample : square());
        vec3 fill = (m.albedo * (.99 - .63 * m.metal)) * mix(lens[10].rgb, lens[9].rgb, m.n.z * .45 + .55);
        vec3 add = key + fill;
        col += depth == 0 ? weight * add : min(weight * add, vec3(spec == 0 ? 1.65 : 5.2));
#ifdef FORGE_NEGATIVE
        // Apportion the indirect highlight cap between the selected lamp and diffuse fill.
        vec3 gain = depth == 0 ? vec3(1.) : min(vec3(1.), vec3(spec == 0 ? 1.65 : 5.2) /
                                                        max(weight * add, vec3(1e-20)));
        recordLamp(weight * key * gain);
#endif
        if (depth >= 2 || (depth == 1 && spec == 0))
            break;
        vec3 f = fresnel(mix(vec3(.04), m.albedo, m.metal), nv);
        float ps = clamp(.05 + .76 * m.metal + peak(f) * .38, .1, .97);
        vec2 u = (depth == 0 ? lensSample : square());
        vec3 newDir;
#ifdef LATIN_SAMPLING
        float component = depth == 0 ? seqMat.y : rn();
#else
        float component = rn();
#endif
        if (component < ps) {
            float a = m.rough * m.rough;
#ifdef GGX_VISIBLE
            vec3 halfv = visibleHalf(-d, m.n, a, u);
#else
            float z = sqrt((1. - u.y) / (1. + (a * a - 1.) * u.y));
            float r = sqrt(max(0., 1. - z * z));
            vec3 halfv = basis(m.n) * vec3(r * cos(6.2831853 * u.x), r * sin(6.2831853 * u.x), z);
#endif
            newDir = reflect(d, halfv);
            if (dot(newDir, m.g) < .00001)
                break;
#ifdef GGX_VISIBLE
            float nl = dot(m.n, newDir);
            if (nl <= .00001)
                break;
            vec3 fr = fresnel(mix(vec3(.04), m.albedo, m.metal), dot(-d, halfv));
            weight *= fr * (smithTransfer(nv, nl, a) / ps);
#else
            weight *= f / ps;
#endif
            spec++;
            px += .001 * a;
        } else {
            vec2 xy = concentric(u);
            newDir = basis(m.n) * vec3(xy, sqrt(max(0., 1. - dot(xy, xy))));
            weight *= m.albedo * (1. - m.metal) * (1. - f) / (1. - ps);
            if (dot(newDir, m.g) < 0.)
                break;
            px += .001;
        }
        if (peak(weight) < .016)
            break;
        o = p + m.g * (.00029 + .000002 * length(p));
        d = normalize(newDir);
        depth++;
    }
    return max(col, vec3(0));
}
layout(r32ui, binding = 4) uniform uimage2D faults;
#ifdef FORGE_NEGATIVE
layout(location = 6) uniform int phaseBegin;
layout(rgba32f, binding = 5) uniform image2DArray lightLayers;
#endif
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy) + ivec2(0, originRow);
    ivec2 sz = imageSize(accum);
    if (any(greaterThanEqual(ip, sz)))
        return;
    ivec2 pixel = ip;
#ifdef FORGE_PROBE_ATLAS
    // See examples/hybrid/bake.py. Keep direction order, local sample ID, aperture
    // and pixel cone width identical to independent square pinhole renders.
    sz = ivec2(sz.x / 27);
    pixel = ip % sz;
    ivec2 tile = ip / sz;
    int face = tile.x + 27 * tile.y, probe = face / 6, laneIndex = probe % 4;
    Light axes = light[4 + face % 6], centres = light[10 + probe / 4];
    vec3 ori = vec3(centres.pos[laneIndex], centres.flux[laneIndex], centres.r[laneIndex]);
    vec3 X = axes.flux.xyz, Y = axes.r.xyz, Z = axes.u.xyz;
#endif
    uint id = uint(pixel.x + pixel.y * sz.x);
    vec4 sum = firstSample == 0 ? vec4(0) : imageLoad(accum, ip);
#ifdef GUIDE_FILTER
    vec4 gn = firstSample == 0 ? vec4(0) : imageLoad(ndBuffer, ip);
    vec4 ga = firstSample == 0 ? vec4(0) : imageLoad(albedoBuffer, ip);
#endif
#ifdef FORGE_NEGATIVE
    vec3 partA = firstSample == phaseBegin ? vec3(0) : imageLoad(lightLayers, ivec3(ip, 0)).rgb;
    vec3 partB = firstSample == phaseBegin ? vec3(0) : imageLoad(lightLayers, ivec3(ip, 1)).rgb;
    vec3 partGlow = firstSample == phaseBegin ? vec3(0) : imageLoad(lightLayers, ivec3(ip, 2)).rgb;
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
#ifndef FORGE_PROBE_ATLAS
        vec3 ori = lens[0].xyz, X = lens[1].xyz, Y = lens[2].xyz, Z = lens[3].xyz;
#endif
        vec3 rd = Z + (X * q.x + Y * q.y) * (36. / lens[0].w);
        vec3 dp = lens[2].w * (X * ap.x + Y * ap.y * .8);
        vec4 nd, alb;
#ifdef FORGE_NEGATIVE
        contributionA = contributionB = contributionGlow = vec3(0);
        selectedLamp = -1;
#endif
        vec3 c = trace(ori + dp, normalize(rd - dp / max(.01, lens[1].w)), px, xi, lt, nd, alb);
#ifdef EMBERS
        c = embers(ori + dp, normalize(rd - dp / max(.01, lens[1].w)), nd.w, c);
#endif
#ifdef MUZZLE_VOLUME
        c = jet(ori + dp, normalize(rd - dp / max(.01, lens[1].w)), nd.w, c);
#endif
        bool bad = any(isnan(c)) || any(isinf(c)) || any(isnan(nd)) || any(isinf(nd)) || any(isnan(alb)) ||
                   any(isinf(alb));
        if (bad) {
            imageAtomicAdd(faults, ivec2(0), 1u);
            c = vec3(0);
            nd = vec4(0, 0, 0, 512);
            alb = vec4(1, 1, 1, 0);
        }
        nd.w = min(nd.w, 65504.);
#ifdef FORGE_NEGATIVE
        float firefly = min(1., 27. / max(.0001, peak(c)));
        partA += contributionA * firefly;
        partB += contributionB * firefly;
        partGlow += contributionGlow * firefly;
#endif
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
#ifdef FORGE_NEGATIVE
    imageStore(lightLayers, ivec3(ip, 0), vec4(partA, 0));
    imageStore(lightLayers, ivec3(ip, 1), vec4(partB, 0));
    imageStore(lightLayers, ivec3(ip, 2), vec4(partGlow, 0));
#endif
#ifdef FORGE_COUNT_RAYS
    commitCounts();
#endif
    imageStore(accum, ip, sum);
}
