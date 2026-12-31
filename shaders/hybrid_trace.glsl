// SPDX-License-Identifier: MIT
// One projection per shutter sample. Keep the primary surface across
// lighting stages, without storing one layer per lamp or sample.
#if defined(DEPTH_LAYERS) && defined(PASS_RESOLVE)
// These units belong to the depth layers here; eight images is the limit.
layout(rgba16f, binding = 3) uniform image2D nearSum;
layout(rgba16f, binding = 5) uniform image2D farSum;
layout(rgba16f, binding = 7) uniform image2D spread;
layout(rgba16f, binding = 1) uniform image2D topSum;
#else
layout(rgba32ui, binding = 3) uniform uimage2D normals;
layout(rgba32ui, binding = 5) uniform uimage2D properties;
#endif
layout(r32ui, binding = 4) uniform uimage2D faults;
layout(rgba32f, binding = 6) uniform image2D filmSample;

vec2 signs(vec2 v) { return mix(vec2(-1.), vec2(1.), greaterThanEqual(v, vec2(0.))); }
uint encodeAxis(vec3 v) {
    v /= abs(v.x) + abs(v.y) + abs(v.z);
    vec2 p = v.z < 0. ? (1. - abs(v.yx)) * signs(v.xy) : v.xy;
    return packSnorm2x16(p);
}
vec3 decodeAxis(uint word) {
    vec2 p = unpackSnorm2x16(word);
    vec3 n = vec3(p, 1. - abs(p.x) - abs(p.y));
    if (n.z < 0.) n.xy = (1. - abs(n.yx)) * signs(n.xy);
    return normalize(n);
}

#if !defined(DEPTH_LAYERS) || !defined(PASS_RESOLVE)
void saveSurface(ivec2 ip, Surf m, float t, float fade) {
    imageStore(normals, ip, uvec4(encodeAxis(m.n), encodeAxis(m.g), floatBitsToUint(t),
                                    packHalf2x16(vec2(m.type, m.trans))));
    imageStore(properties, ip, uvec4(packHalf2x16(m.albedo.xy), packHalf2x16(vec2(m.albedo.b, m.metal)),
                                      floatBitsToUint(m.rough), floatBitsToUint(fade)));
}
Surf readSurface(ivec2 ip, uvec4 data, out float fade) {
    uvec4 props = imageLoad(properties, ip);
    vec2 bm = unpackHalf2x16(props.y), tt = unpackHalf2x16(data.w);
    fade = uintBitsToFloat(props.w);
    return Surf(vec3(unpackHalf2x16(props.x), bm.x), decodeAxis(data.x), decodeAxis(data.y),
                vec3(0), uintBitsToFloat(props.z), bm.y, tt.x, tt.y);
}
#endif

// Keep a separate random stream for each estimator. A different shadow
// algorithm must not rotate all the glossy lobes in the A/B comparison.
vec2 sequence(uint pixel, uint salt, vec2 stepSize) {
    seed = hash(pixel * 25567u + salt);
    vec2 pair = fract(square() + float(firstSample) * stepSize);
    seed = hash(seed + uint(firstSample) * 98377u);
    return pair;
}
bool bad3(vec3 c) { return any(isnan(c)) || any(isinf(c)); }
// Ambient occlusion of the fill and probe light at the visible surface.
// Stays one inside reflections and wherever the film look is off.
vec3 ambientShade = vec3(1.);
vec3 fillLight(Surf m) {
    return (m.albedo * (.99 - .63 * m.metal)) * mix(lens[10].rgb, lens[9].rgb, m.n.z * .45 + .55) * ambientShade;
}
vec3 indirect(vec3 p, vec3 d, Surf m) {
    vec3 f = fresnel(mix(vec3(.04), m.albedo, m.metal), max(.0001, dot(-d, m.n)));
    return m.albedo * (1. - m.metal) * (1. - f) * bounceLight(p, m.n) * ambientShade;
}
#ifdef FILM_LOOK
float sceneDepth(ivec2 q) { vec4 v = texelFetch(visibility, q, 0); return v.z == 0. ? 1e6 : v.w; }
vec3 pixelRay(vec2 pix, ivec2 size, vec3 dp) {
    vec2 uv = (pix + sensor.xy - .5 * vec2(size)) / float(size.x);
    return lens[3].xyz + (lens[1].xyz * uv.x - lens[2].xyz * uv.y) * (36. / lens[0].w) - dp / max(.01, lens[1].w);
}
#endif
#if defined(PASS_DIRECT) && defined(FILM_LOOK)
layout(binding = 16) uniform sampler2D occlusionMap;
// Depth-aware 3x3 gather of the quarter-resolution horizon term, with the
// multi-bounce colour fit so bright albedo is not greyed.
vec3 occlusionAt(ivec2 ip, float z, vec3 albedo) {
    if (filmLight.x <= 0.) return vec3(1.);
    ivec2 halfIp = ip / 4, lim = textureSize(occlusionMap, 0) - 1;
    float sum = 0., wsum = 0.;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            vec4 s = texelFetch(occlusionMap, clamp(halfIp + ivec2(i, j), ivec2(0), lim), 0);
            vec2 off = vec2(halfIp * 4 + 2 + ivec2(i, j) * 4 - ip) / 4.;
            float w = exp(-abs(s.y - z) / (.015 * z + .002) - .5 * dot(off, off));
            sum += s.x * w;
            wsum += w;
        }
    float ao = wsum > 1e-3 ? sum / wsum : 1.;
    vec3 a = 2.0404 * albedo - .3324, b = -4.7951 * albedo + .6417, c = 2.7552 * albedo + .6903;
    vec3 bounce = max(vec3(ao), ((ao * a + b) * ao + c) * ao);
    return mix(vec3(1.), bounce, filmLight.x);
}
#endif
#ifdef PASS_OCCLUSION
// Ground-truth-style horizon occlusion (Jimenez 2016, XeGTAO arcs) at quarter
// resolution from this phase's visibility depth. Two slices per pixel,
// rotated per pixel and per phase, so the shutter integrates more.
layout(rgba16f, binding = 7) writeonly uniform image2D occlusionOut;
void occlusionPass(ivec2 hp, ivec2 size) {
    ivec2 ip = min(hp * 4 + 1 + 2 * ivec2(firstSample & 1, (firstSample >> 1) & 1), size - 1);
    float z = sceneDepth(ip);
    uvec4 data = imageLoad(normals, ip);
    if (z >= 1e5 || data.z == 0u) { imageStore(occlusionOut, hp, vec4(1., z, 0., 0.)); return; }
    vec3 X = lens[1].xyz, Yv = lens[2].xyz;
    vec3 dp = lens[2].w * (X * sensor.z + Yv * sensor.w * .8);
    vec3 o = lens[0].xyz + dp;
    vec3 P = o + pixelRay(vec2(ip), size, dp) * z;
    vec3 V = normalize(o - P);
    vec3 n = decodeAxis(data.y);
    if (dot(n, V) < 0.) n = -n;
    const float R = .42;
    float pixel = z * 36. / lens[0].w / float(size.x);
    float rpx = clamp(R / pixel, 4., .07 * float(size.x));
    float noise = fract(52.9829189 * fract(dot(vec2(hp), vec2(.06711056, .00583715))) + .618034 * float(firstSample));
    float jitter = fract(noise * 7.13 + .31);
    const int slices = 2, steps = 6;
    float visible = 0.;
    for (int s = 0; s < slices; ++s) {
        float phi = PI * (float(s) + noise) / float(slices);
        vec2 omega = vec2(cos(phi), -sin(phi));
        vec3 dir = X * cos(phi) + Yv * sin(phi);
        vec3 ortho = dir - dot(dir, V) * V;
        vec3 axis = normalize(cross(dir, V));
        vec3 projN = n - axis * dot(n, axis);
        float projLen = length(projN);
        if (projLen < 1e-4) { visible += 1.; continue; }
        float cosN = clamp(dot(projN, V) / projLen, -1., 1.);
        float nAng = sign(dot(ortho, projN)) * acos(cosN);
        float low0 = cos(nAng + PI * .5), low1 = cos(nAng - PI * .5);
        float hc0 = low0, hc1 = low1;
        for (int k = 0; k < steps; ++k) {
            float f = (float(k) + jitter) / float(steps);
            vec2 off = omega * (1.5 + f * f * rpx);
            for (int side = 0; side < 2; ++side) {
                ivec2 q = ivec2(floor(vec2(ip) + .5 + (side == 0 ? off : -off)));
                if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
                float zq = sceneDepth(q);
                if (zq >= 1e5) continue;
                vec3 v = o + pixelRay(vec2(q), size, dp) * zq - P;
                float d = length(v);
                float c = dot(v, V) / max(d, 1e-5);
                float w = sat(1. - d * d / (R * R));
                if (side == 0) hc0 = max(hc0, mix(low0, c, w));
                else hc1 = max(hc1, mix(low1, c, w));
            }
        }
        float h0 = -acos(clamp(hc1, -1., 1.)), h1 = acos(clamp(hc0, -1., 1.));
        h0 = nAng + clamp(h0 - nAng, -PI * .5, PI * .5);
        h1 = nAng + clamp(h1 - nAng, -PI * .5, PI * .5);
        float sinN = sin(nAng);
        float arc0 = (cosN + 2. * h0 * sinN - cos(2. * h0 - nAng)) * .25;
        float arc1 = (cosN + 2. * h1 * sinN - cos(2. * h1 - nAng)) * .25;
        visible += projLen * (arc0 + arc1);
    }
    imageStore(occlusionOut, hp, vec4(clamp(visible / float(slices), 0., 1.), z, 0., 0.));
}
#endif
vec3 illuminate(vec3 p, vec3 d, Surf m, vec2 xi) {
#ifdef HYBRID_MAPS
    vec3 k = mappedDirect(p, -d, m, xi);
#else
    vec3 k = direct(p, -d, m, xi);
#endif
    if (m.trans > 0.) {
        vec3 sky = atmosphere(reflect(d, m.n));
        if (m.type == 7.) return .144 * sky + .45 * k;
        float f = (m.metal > .61 ? .105 : .072) + .837 * pow5(1. - sat(dot(-d, m.n)));
        return .122 * f * sky + .59 * k;
    }
    return k + fillLight(m);
}

Hit hitScene(vec3 o, vec3 d) {
#ifdef FORGE_COUNT_RAYS
    ++continuations;
#endif
    Hit h = Hit(INF, -1, false, vec2(0.));
    if (moving > 0) walk(o, d, true, false, h);
    walk(o, d, false, false, h);
    return h;
}

#ifdef PASS_SURFACE
void guide(ivec2 ip, vec4 nd, vec4 alb) {
    nd.w = min(nd.w, 65504.);
#ifdef GUIDE_FILTER
    vec4 gn = firstSample == 0 ? vec4(0.,0.,0.,nd.w) : imageLoad(ndBuffer, ip);
    vec4 ga = firstSample == 0 ? vec4(0.,0.,0.,alb.w) : imageLoad(albedoBuffer, ip);
    gn.xyz += nd.xyz;
    ga.xyz += alb.xyz * alb.xyz;
    if (firstSample + 1 == spp) {
        gn.xyz = clamp(gn.xyz / float(spp), vec3(-1.), vec3(1.));
        ga.xyz = sqrt(max(ga.xyz / float(spp), vec3(0.)));
    }
    imageStore(ndBuffer, ip, gn);
    imageStore(albedoBuffer, ip, ga);
#else
#ifdef DEPTH_LAYERS
    // A phase that sees past a defocused foreground describes the pixel better.
    // Only past three pixels, where the near layer holds the whole surface: a mark
    // set earlier would draw a contour across a face that leaves the focus.
    bool nearer = nd.w < lens[1].w && abs(alb.w) > 3.;
    if (firstSample > 0 && (nearer || abs(imageLoad(albedoBuffer, ip).w) < 2047.)) return;
    if (nearer) alb.w = alb.w < 0. ? -2048. : 2048.;
#else
    if (firstSample > 0) return;
#endif
    imageStore(ndBuffer, ip, nd);
    imageStore(albedoBuffer, ip, alb);
#endif
}

void evaluateSurface(ivec2 ip, vec3 o, vec3 d, float px) {
    vec4 nd = vec4(0,0,0,512), alb = vec4(1,1,1,0);
    vec3 c = vec3(0.), weight = vec3(1.);
    float flight = 0.;
    Hit h = primaryHit();
    bool primary = true, bent = false, regular = false;
#ifdef HORIZON
    bent = bend(o,d,h.t,c,weight,flight,nd,alb,primary);
    if (bent && peak(weight) >= .008) h = hitScene(o,d);
#endif
    for (int k = 0; k < 7; ++k) {
        if (peak(weight) < .008) break;
        if (h.i < 0) { c += weight * atmosphere(d); break; }
        flight += h.t;
        vec3 p = o + h.t * d;
#ifdef FORGE_COUNT_RAYS
        ++surfaces;
#endif
        Surf m = surface(p, d, h, max(.00001, flight * px), true);
        if (m.trans >= .999) {
            // Kind 9, a glow: adds light and stops nothing.
            if (m.type == 9.) c += weight * m.emit;
            o = p + d * .00029;
            flight += .00029;
            h = hitScene(o,d);
            continue;
        }
        if (primary) {
            float fade = exp(-lens[4].a * flight);
            float phase = max(.0, dot(lens[11].xyz, d));
            vec3 haze = lens[6].rgb * (.78 + .22 * sat(.5 + d.z));
            if (lens[11].w > 0.)
                haze += lens[11].w * lens[12].rgb * (.24 * pow(phase, 12.) + .79 * pow(phase, 55.));
#ifdef FILM_LOOK
            // The lit air comes from the volume pass; keep part of the veil.
            // It gathers with distance: near blacks stay black, far walls take its colour.
            // Bright mist is held back up close. Under a daylight sky it returns in
            // depth, where it is the light itself and thin shapes read against it.
            const vec3 Y = vec3(.2126, .7152, .0722);
            float mistY = dot(lens[6].rgb, Y), brake = 1. / (1. + 60. * mistY * mistY);
            brake = mix(brake, 1., smoothstep(.15, .22, dot(lens[4].rgb, Y)) * smoothstep(.10, .50, 1. - fade));
            if (filmLight.w < 1.) haze *= filmLight.w * smoothstep(.0, .22, 1. - fade) * brake;
#endif
            c += haze * (1. - fade);
            weight *= fade;
            float coc = lens[2].w * abs(1. / flight - 1. / lens[1].w) / px;
            nd = vec4(m.n, flight);
            float most = 40.;
#ifdef FILM_LOOK
            if (filmLight.w < 1.) most = max(most, .045 / px * 36. / lens[0].w);
#endif
            alb = vec4(clamp(sqrt(m.albedo + .038) * .86 + .11, vec3(.18), vec3(1.)), min(most, coc));
            if (peak(m.emit) > .08 || m.trans > .01) alb.xyz = vec3(1.);
#ifdef FILM_LOOK
            // The sign of the guide's blur radius marks skin for the SSS pass.
            if (m.type == 4. && filmLight.z > 0.) alb.w = -(alb.w + .004);
#endif
        }
        c += weight * m.emit;
        if (m.type == 1. || m.type == 8.) break;
        if (bent) {
            // An effect may have changed the ray direction. Shade locally,
            // without reprojecting that hit down the straight camera ray.
            c += weight * (illuminate(p, d, m, square()) + indirect(p,d,m));
            break;
        }
        if (bad3(m.n) || bad3(m.g) || bad3(m.albedo)) {
            imageAtomicAdd(faults, ivec2(0), 1u);
            break;
        }
        regular = true;
        saveSurface(ip, m, flight, weight.x);
        break;
    }
    if (!regular) imageStore(normals, ip, uvec4(0));
    if (bad3(nd.xyz) || bad3(alb.xyz) || isnan(nd.w) || isnan(alb.w)) {
        imageAtomicAdd(faults, ivec2(0), 1u);
        nd = vec4(0.,0.,0.,512.);
        alb = vec4(1.,1.,1.,0.);
    }
    guide(ip, nd, alb);
    imageStore(filmSample, ip, vec4(c, nd.w));
}
#endif

layout(location=12) uniform int uniformLighting;
// Lobes are traced, shared and filtered afresh: the centre of the exposure,
// or any later phase once the lamps have drifted from the centre.
layout(location=13) uniform int freshLobes;
#if defined(PASS_DIRECT) || defined(PASS_GLOSS) || defined(PASS_SELECT) || defined(PASS_BLUR_X) || defined(PASS_BLUR_Y)
#ifdef EXPOSURE_CACHE
layout(rgba32ui, binding = 7) uniform uimage2D response;
// Compressed compatibility class for glossy lobes. Never re-use a response
// across frames, on transmissive surfaces, or on strongly divergent normals.
// Quantize the low 11 mantissa bits of depth only in this auxiliary cache.
uint classOf(Surf s) {
    uvec3 c = uvec3(.5 + sqrt(clamp(s.albedo, 0., 1.)) * 7.);
    return c.x | (c.y<<3u) | (c.z<<6u) | (uint(s.metal*3.+.5)<<9u);
}
uvec4 recordGloss(vec3 radiance, Surf s, float t, uint axis) {
    return uvec4(packHalf2x16(radiance.xy), packHalf2x16(vec2(radiance.z, s.rough)),
                 axis, (floatBitsToUint(t) & 0xfffff800u) | classOf(s));
}
// Out of focus, the aperture integral already spreads a reflection over
// the circle of confusion. The lobe of a nearby point is then sufficient.
float matchRelax = 1.;
bool matchGloss(uvec4 sampleData, Surf s, float t, out vec3 value) {
    if (sampleData.w == 0u) return false;
    uint have = sampleData.w & 2047u, want = classOf(s);
    if (have != want) {
        // Textured albedo under a defocused pixel: same metal class and
        // neighbouring albedo bins only.
        if (matchRelax <= 1. || (have >> 9u) != (want >> 9u)) return false;
        ivec3 d = abs(ivec3(have & 7u, (have >> 3u) & 7u, (have >> 6u) & 7u) -
                      ivec3(want & 7u, (want >> 3u) & 7u, (want >> 6u) & 7u));
        if (max(d.x, max(d.y, d.z)) > 1) return false;
    }
    float z = uintBitsToFloat(sampleData.w & 0xfffff800u);
    if (abs(t - z) > .007 * t * min(matchRelax, 3.)) return false;
    vec2 b = unpackHalf2x16(sampleData.y);
    if (abs(s.rough - b.y) > .050 * sqrt(matchRelax)) return false;
    #ifdef PASS_DIRECT
    float maxDeviation = clamp(.012 * s.rough * s.rough, .000004, .0002);
#else
    float maxDeviation = matchRelax > 1. ? min(.12, max(.175 * s.rough * s.rough, .002) * matchRelax)
                                         : clamp(.175 * s.rough * s.rough, .0002, .009);
#endif
    if (dot(s.n, decodeAxis(sampleData.z)) < 1. - maxDeviation) return false;
    value = vec3(unpackHalf2x16(sampleData.x), b.x);
    return true;
}
#endif
bool glossy(Surf s, vec3 d, vec3 weight, int stepId) {
    if (s.trans > 0.) return true;
    vec3 f = fresnel(mix(vec3(.04), s.albedo, s.metal), dot(-d,s.n));
    // Very rough lobes are part of the low-frequency approximation.
    return s.rough < (stepId == 0 ? .50 : .36) && peak(f * weight) > (stepId == 0 ? .025 : .13);
}

#endif
#ifdef PASS_GLOSS
// Distance of the first solid thing behind clear panes, for its own focus,
// and the light that belongs to the panes themselves.
float through = -1.;
vec3 onPane = vec3(0.);
vec3 secondary(vec3 p, vec3 d, float dist, float px, Surf m, vec2 xi) {
    vec3 result = vec3(0.), weight = vec3(1.);
    bool underVisor = false;
    int shinyHits = 0;
    bool clear = m.trans > 0. && (m.type != 3. || m.metal <= .61);
    for (int stepId = 0; stepId < 4; ++stepId) {
        if (!glossy(m, d, weight, stepId)) break;
        vec3 o;
        float nv = max(dot(-d, m.n), .0001);
        if (m.trans > 0.) {
            if (m.type == 3.) {
                bool visor = m.metal > .61;
                float f = (visor ? .105 : .072) + .837 * pow5(1. - nv);
                // Every phase carries the view behind the pane. The first two layers
                // add one deterministic reflection each instead of choosing at random.
                bool watchGlass=m.metal>.36 && m.metal<.61;
                f *= watchGlass ? .83 : .66;
                if (stepId<2 && peak(weight)*f>.009) {
                    vec3 r=reflect(d,m.n);
                    vec3 a=p+r*.00048;
                    Hit rh=hitScene(a,r);
                    vec3 glint=atmosphere(r);
                    if (rh.i>=0) {
                        vec3 b=a+r*rh.t;
                        Surf coat=surface(b,r,rh,max(.00001,(dist+rh.t)*px),false);
                        glint=coat.emit+.088*glint;
                        if(coat.trans<.01 && coat.type!=1. && coat.type!=8.)
                            glint+=illuminate(b,r,coat,vec2(.5))+.81*indirect(b,r,coat);
                    }
                    result+=weight*vec3(.78,.89,1.)*f*min(vec3(5.1),glint);
                }
                if (underVisor && visor) break;
                underVisor = underVisor || visor;
                vec3 throughGlass=watchGlass ? vec3(.96,.961,.996) : vec3(.964,.98,.997);
                weight *= (visor ? vec3(.578,.587,.675) : throughGlass)*(1. - f);
                d=normalize(mix(d,-m.n,watchGlass ? .013 : .00098));
            } else {
                vec3 r = refract(d, m.n, dot(d, m.n) < 0. ? .81 : 1.23);
                d = dot(r,r) > .1 ? r : reflect(d, m.n);
                weight *= vec3(.53,.96,.78);
            }
            o = p + .00038 * d;
        } else {
            if (shinyHits >= 2) break;
            float a = m.rough * m.rough;
            vec3 micro = visibleHalf(-d, m.n, a, xi);
            vec3 r = reflect(d, micro);
            float nl = dot(r, m.n);
            if (nl < .00001 || dot(r, m.g) < .00001) break;
            vec3 f = fresnel(mix(vec3(.04),m.albedo,m.metal), dot(-d,micro));
            weight *= f * smithTransfer(nv,nl,a);
            o = p + m.g * (.00029 + .000002 * length(p));
            d = normalize(r);
            px += .001 * a;
            ++shinyHits;
        }
        clear = clear && m.trans > 0.;
        if (clear) onPane = result;
        if (peak(weight) < .016) break;
        for (int k = 0; k < 5; ++k) {
            Hit h = hitScene(o,d);
            if (underVisor && h.t > .42)
                return result + weight * vec3(.009, .014, .028);
            if (h.i < 0) { if (clear) through = 512.; return result + weight * atmosphere(d); }
            dist += h.t;
            p = o + h.t * d;
#ifdef FORGE_COUNT_RAYS
            ++surfaces;
#endif
            m = surface(p, d, h, max(.00001,dist * px), shinyHits < 2);
            if (m.trans < .999) break;
            if (m.type == 9.) result += weight * min(m.emit, vec3(6.));
            o = p + d * .00029;
        }
        if (clear) through = dist;
        if (m.trans >= .999) break;
        result += weight * min(m.emit, vec3(6.));
        if (m.type == 1. || m.type == 8.) break;
        vec3 add = illuminate(p, d, m, square());
        if (m.trans == 0. && shinyHits < 2)
            add += indirect(p,d,m);
        result += min(weight * add, vec3(5.2));
        if (shinyHits >= 2) break;
        xi = square();
    }
    return result;
}
#endif

#ifdef PASS_AIR
// Light in the air: single scattering from every lamp along the central
// camera ray, shadowed by the same maps as the surfaces (or by one traced
// shadow ray per step where panes forbid maps). Quarter resolution, once
// per frame, jittered per pixel; the composite pass removes the jitter.
layout(rgba16f, binding = 7) writeonly uniform image2D airOut;
layout(binding = 7) uniform sampler2D centralGeometry;
// x: density multiplier, y: anisotropy, z: longest march, w: unused.
layout(location = 15) uniform vec4 filmAir;
float phaseHG(float c, float g) {
    float k = 1. + g * g - 2. * g * c;
    return (1. - g * g) / (12.566371 * k * sqrt(k));
}
vec3 lampAt(int i, vec3 x, out vec3 wi, out float dist) {
    Light l = light[i];
    if (l.pos.w < 0.) {
        wi = normalize(l.pos.xyz);
        dist = 1e4;
        return l.flux.rgb * max(l.flux.w, 0.);
    }
    vec3 a = l.pos.xyz - x;
    dist = length(a);
    wi = a / max(dist, 1e-6);
    float cone = l.r.w != 0. ? lampCone(l, wi) : 1.;
    return l.flux.rgb * max(l.flux.w, 0.) * cone / (dist * dist + l.pos.w * l.pos.w + .0001);
}
void airPass(ivec2 lp, ivec2 size) {
    ivec2 ip = min(lp * 4 + 2, size - 1);
    float far = texelFetch(centralGeometry, ip, 0).w;
    vec2 uv = (vec2(ip) + .5 - .5 * vec2(size)) / float(size.x);
    vec3 o = lens[0].xyz;
    vec3 d = normalize(lens[3].xyz + (lens[1].xyz * uv.x - lens[2].xyz * uv.y) * (36. / lens[0].w));
    float sigma = max(lens[4].w, 0.) * filmAir.x;
    float tEnd = min(far >= 511. ? filmAir.z : far, filmAir.z);
    if (sigma <= 0. || tEnd <= .01) { imageStore(airOut, lp, vec4(0., 0., 0., tEnd)); return; }
    int nl = int(lens[8].z);
    uint mask = 0u;
    float lampWeight[32];
    for (int i = 0; i < nl; ++i) {
        lampWeight[i] = 0.;
        Light l = light[i];
        if (l.flux.w <= 0.) continue;
        if (l.pos.w < 0.) { mask |= 1u << uint(i); lampWeight[i] = sigma * peak(l.flux.rgb) * max(l.flux.w, 0.) * tEnd * .2; continue; }
        vec3 a = l.pos.xyz - o;
        float tc = clamp(dot(a, d), 0., tEnd);
        vec3 m = a - d * tc;
        float reach = sqrt(dot(m, m) + l.pos.w * l.pos.w + .0001);
        // Line integral of 1/r^2 past the lamp is at most pi/reach.
        float estimate = l.flux.w * peak(l.flux.rgb) * 3.14159 / reach * sigma * .2;
        if (estimate > 1.5e-4) mask |= 1u << uint(i);
        lampWeight[i] = estimate;
    }
    vec3 sum = vec3(0.);
    // Equi-angular sampling per lamp (Kulla and Fajardo 2012): stratified
    // samples crowd where the ray passes the lamp, so the line integral of
    // 1/r^2 has little variance. The stratum offset is fixed per pixel and
    // does not change between frames, so residual noise cannot crawl.
    // A 4x4 ordered set: any 4x4 window of the composite holds every offset
    // once, so the pattern cancels instead of sitting on the picture like dirt.
    const int order[16] = int[16](0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5);
    float jitter = (float(order[(lp.y & 3) * 4 + (lp.x & 3)]) + .5) / 16.;
    float ext = max(lens[4].w, 0.);
#ifdef HYBRID_MAPS
    const int samples = 12;
#else
    const int samples = 1;
#endif
#ifdef HYBRID_MAPS
    for (int i = 0; i < nl && mask != 0u; ++i) {
        if ((mask & (1u << uint(i))) == 0u) continue;
        float weight = 1.;
        int pick0 = 0;
#else
    // Traced shadows: one lamp per sample, chosen by its estimate, so the
    // cost is a fixed number of shadow rays whatever the lamp count.
    float lampSum = 0.;
    for (int i = 0; i < nl; ++i) if ((mask & (1u << uint(i))) != 0u) lampSum += lampWeight[i];
    for (int k0 = 0; k0 < 20 && lampSum > 0.; ++k0) {
        float pick = (float(k0) + fract(jitter * 3.7 + .31)) / 20. * lampSum;
        int i = 0;
        float run = 0.;
        for (int m = 0; m < nl; ++m) {
            if ((mask & (1u << uint(m))) == 0u) continue;
            i = m;
            run += lampWeight[m];
            if (run >= pick) break;
        }
        float weight = lampSum / max(lampWeight[i], 1e-12) / 20.;
        int pick0 = k0;
#endif
        Light l = light[i];
        bool sun = l.pos.w < 0.;
        float delta = sun ? 0. : dot(l.pos.xyz - o, d);
        float D = sun ? 1. : max(length(l.pos.xyz - o - d * delta), max(l.pos.w, .01));
        float a0 = atan(-delta / D), a1 = atan((tEnd - delta) / D);
        for (int k = 0; k < samples; ++k) {
            float u = (float(k) + fract(jitter + .618034 * float(i) + .7548777 * float(pick0))) / float(samples);
            float t, pdf;
            if (sun) {
                t = u * tEnd;
                pdf = 1. / tEnd;
            } else {
                float y = D * tan(mix(a0, a1, u));
                t = clamp(delta + y, 0., tEnd);
                pdf = D / ((a1 - a0) * (D * D + y * y) + 1e-9);
            }
            vec3 x = o + d * t;
            vec3 wi;
            float dist;
            vec3 li = lampAt(i, x, wi, dist) * phaseHG(dot(wi, d), filmAir.y);
            if (peak(li) < 1e-7) continue;
#ifdef HYBRID_MAPS
            float vis = mapVisibility(i, x, wi, 0., vec2(.5));
#else
#ifdef TINTED_SHADOW
            filterLight = vec3(1.);
#endif
            float vis = blocked(x, wi, max(.0002, min(dist, 200.) - .01)) ? 0. : 1.;
#ifdef TINTED_SHADOW
            li *= filterLight;
#endif
#endif
            sum += weight * exp(-ext * t) * sigma * li * vis / (pdf * float(samples));
        }
    }
    if (bad3(sum)) sum = vec3(0.);
    imageStore(airOut, lp, vec4(min(sum, vec3(60000.)), tEnd));
}
#endif
#ifdef EXPOSURE_CACHE
layout(std430,binding=TICKET_SLOT) buffer ReflectionDispatch {
    uint groupsX, groupsY, groupsZ, totalTickets;
    uint pixels[];
};
#ifdef PASS_SELECT
shared uint localCount, firstTicket;
void queuePixel(bool needed, uint id) {
    // All invocations, including padding outside the viewport, participate.
    if (gl_LocalInvocationIndex == 0u) localCount = 0u;
    barrier();
    uint at = needed ? atomicAdd(localCount, 1u) : 0u;
    barrier();
    if (gl_LocalInvocationIndex == 0u && localCount != 0u) {
        firstTicket = atomicAdd(totalTickets, localCount);
        // 128 groups per row, 64 lanes per group. With the supported maximum
        // image size, at most 4096 rows are launched by the indirect command.
        atomicMax(groupsY, min(4096u, (firstTicket + localCount + 8191u) / 8192u));
    }
    barrier();
    if (needed) pixels[firstTicket + at] = id;
}
#endif
#endif
#if defined(PASS_BLUR_X) || defined(PASS_BLUR_Y)
uvec4 sourceLobe(ivec2 ip) {
#ifdef PASS_BLUR_X
    uvec4 item = imageLoad(response, ip);
    if ((item.y & 0x80000000u) != 0u) {
        ivec2 offset = ivec2(item.y & 1u, (item.y>>1u) & 1u);
        uvec4 anchor = imageLoad(response, ip-offset);
        item.x = anchor.x;
        item.y = (item.y & 0x7fff0000u) | (anchor.y & 65535u);
    }
    return item;
#else
    return imageLoad(properties, ip);
#endif
}
void blurLobe(ivec2 ip, ivec2 size) {
    uvec4 a = sourceLobe(ip);
    if (a.w != 0u) {
        vec3 n = decodeAxis(a.z);
        vec2 br = unpackHalf2x16(a.y);
        float z = uintBitsToFloat(a.w & 0xfffff800u);
        vec3 sum = vec3(unpackHalf2x16(a.x), br.x);
        float wt = 1.;
        float roughness = br.y;
        float radius = clamp(float(size.x) * (.00068 + .078 * roughness*roughness), 1.4, min(15.,float(size.x)*.004+3.));
        int taps = int(ceil(radius));
        float inv = 1. / max(.0001, .48 * radius*radius);
        float normalCost = 4. / (.006 + roughness*roughness);
        // Filter only reflected radiance. Do not mix across material changes,
        // disocclusions, or sharp changes of the reflection direction.
        for (int j=-taps; j<=taps; ++j) {
            if (j==0) continue;
#ifdef PASS_BLUR_X
            ivec2 pos = ip + ivec2(j,0);
#else
            ivec2 pos = ip + ivec2(0,j);
#endif
            if (any(lessThan(pos,ivec2(0))) || any(greaterThanEqual(pos,size))) continue;
            uvec4 b = sourceLobe(pos);
            if (b.w == 0u || ((b.w ^ a.w) & 1536u) != 0u) continue;
            float depth = uintBitsToFloat(b.w & 0xfffff800u);
            float dz = abs(depth / z - 1.);
            if (dz > .03) continue;
            float ang = max(0.,1. - dot(n, decodeAxis(b.z)));
            float w = exp2(-float(j*j)*inv - dz*72. - ang*normalCost);
            sum += w * vec3(unpackHalf2x16(b.x),unpackHalf2x16(b.y).x);
            wt += w;
        }
        vec3 value = sum / wt;
        a.xy = uvec2(packHalf2x16(value.xy), packHalf2x16(vec2(value.z, br.y)));
#ifdef PASS_BLUR_Y
        vec4 prev = imageLoad(filmSample,ip);
        imageStore(filmSample,ip,vec4(prev.xyz + exp(-lens[4].a * prev.w) * value, prev.w));
#endif
    }
#ifdef PASS_BLUR_X
    imageStore(properties,ip,a);
#else
    imageStore(response,ip,a);
#endif
}
#endif
#ifdef PASS_SELECT
// A broad glossy lobe covers several photosites. Subsample only its
// interior. Thin silhouettes, transmission and separated surfaces still
// launch their own rays. Use actual neighbouring records after compaction.
bool sharesLobe(ivec2 ip, Surf m, float t, uvec4 data) {
    float span = lens[0].w * float(imageSize(filmSample).x) / 36.;
    // Fix the lattice for the entire shot, including focal-length pulls.
    ivec2 extent = imageSize(filmSample);
    ivec2 anchor = max(extent.x, extent.y) >= 3000 ? ip & ivec2(-2) : ip - ivec2((ip.x ^ ip.y) & 1, 0);
    if (anchor.x < 0 || all(equal(ip,anchor)) || m.rough * m.rough * span < 66.) return false;
    uvec4 nd = imageLoad(normals,anchor);
    if (nd.z == 0u || abs(uintBitsToFloat(nd.z) - t) > .005 * t) return false;
    float fade;
    Surf a = readSurface(anchor,nd,fade);
    if (a.trans > 0. || a.rough >= .50 || abs(a.rough - m.rough) > .065 ||
        abs(a.metal - m.metal) > .095 || max(max(abs(a.albedo.x-m.albedo.x),
        abs(a.albedo.y-m.albedo.y)),abs(a.albedo.z-m.albedo.z)) > .13) return false;
    if (dot(a.n, m.n) < 1. - min(.006,.069 * m.rough * m.rough)) return false;
    // The aligned pixel must be an unconditional producer. Dielectrics with
    // low Fresnel response can take the field branch and are not producers.
    if (peak(mix(vec3(.04),a.albedo,a.metal)) < .055 || a.metal < .14) return false;
    uvec4 rec = recordGloss(vec3(0.),m,t,data.x);
    rec.y |= 0x80000000u | uint(ip.x - anchor.x) | (uint(ip.y - anchor.y)<<1u);
    imageStore(response,ip,rec);
    return true;
}
bool needsRay(ivec2 ip, ivec2 size) {
    if (freshLobes != 0) imageStore(response, ip, uvec4(0));
    uvec4 data = imageLoad(normals,ip);
    if (data.z == 0u) return false;
    float t = uintBitsToFloat(data.z), fade;
    Surf m = readSurface(ip,data,fade);
    if (m.trans > 0.) return true;
    vec3 x = lens[1].xyz, y = lens[2].xyz;
    vec2 uv = (vec2(ip) + sensor.xy - .5 * vec2(size)) / float(size.x);
    vec3 dp = lens[2].w * (x * sensor.z + y * sensor.w * .8);
    vec3 d = normalize(lens[3].xyz + (x * uv.x - y * uv.y) * (36. / lens[0].w) - dp / max(.01,lens[1].w));
    if (!glossy(m,d,vec3(1.),0)) return false;
    vec3 F = fresnel(mix(vec3(.04),m.albedo,m.metal), max(.0001,dot(-d,m.n)));
    vec3 value;
    bool field = peak(F) < .054 && m.rough >= .13;
    // A pixel that took the field at the centre of the exposure keeps it
    // while its Fresnel response stays close to the threshold.
    if (!field && freshLobes == 0 && m.rough >= .13 && peak(F) < .09 &&
        imageLoad(response, ip).w == 0u)
        field = true;
    if (field) {
        vec3 p = lens[0].xyz + dp + t*d;
        value = F * bounceLight(p,reflect(d,m.n));
    } else {
        if (freshLobes != 0) return !sharesLobe(ip,m,t,data);
        if (uniformLighting == 0) return true;
        float coc = lens[2].w * abs(1. / t - 1. / lens[1].w) * float(size.x) * lens[0].w / 36.;
        matchRelax = clamp(.25 * coc * coc, 1., 16.);
        bool found = matchGloss(imageLoad(response, ip), m, t, value);
        // A silhouette often moves by a fraction of a pixel. Search only
        // inside this exposure, then queue a real ray for disocclusions.
        for(int i=0; i<4 && !found; ++i) {
            const ivec2 offsets[4]=ivec2[4](ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1));
            ivec2 q=clamp(ip+offsets[i],ivec2(0),size-1);
            found=matchGloss(imageLoad(response,q),m,t,value);
        }
        if (!found) return true;
    }
    vec4 prev = imageLoad(filmSample,ip);
    imageStore(filmSample,ip,vec4(prev.xyz + fade * value, prev.w));
    return false;
}
#endif
#ifdef DEPTH_LAYERS
// Signed radius on the sensor in pixels, positive in front of the focus. The
// focus is a plane: measure depth along the axis, not distance along the ray.
float circle(float depth, float px) {
    return lens[2].w * (1. / max(depth, .0001) - 1. / max(lens[1].w, .0001)) / px;
}
float widest(ivec2 size) { return .045 * float(size.x); }
// A layer keeps one thing per pixel: the one with the widest circle. Averaging
// two would spread a sharp edge as far as the blurred set behind it. What has
// a much smaller circle drops one layer down: top, near, far, sharp. The sharp
// layer needs no filing: it is whatever the total holds beyond the others.
// Top holds what passes in front of a near thing.
void fileFar(inout vec4 f, inout float s, vec4 light, float radius) {
    float known = f.a > 0. ? s / f.a : radius;
    if (radius < .5 * known) return;
    if (.5 * radius > known) f = vec4(0.), s = 0.;
    f += light;
    s += radius * light.a;
}
void fileLight(inout vec4 w, inout vec4 n, inout vec4 f, inout vec4 s, vec4 light, float coc) {
    float radius = abs(coc), away = smoothstep(1., 3., radius), known = n.a > 0. ? s.x / n.a : radius;
    if (away <= 0.) return;
    light *= away;
    if (coc <= 0.) {
        fileFar(f, s.y, light, radius);
        return;
    }
    if (.45 * radius > known) {
        w += light;
        s.z += radius * light.a;
        return;
    }
    if (radius < .45 * known) {
        if (w.a > 0. && known < .45 * s.z / w.a) {
            fileFar(f, s.y, light, radius);
            return;
        }
        w += n;
        s.z += s.x;
        n = vec4(0.), s.x = 0.;
    }
    n += light;
    s.x += radius * light.a;
}
#endif
void main() {
    ivec2 ip = ivec2(gl_GlobalInvocationID.xy) + ivec2(0,originRow);
    ivec2 size = imageSize(filmSample);
#if defined(PASS_GLOSS) && defined(EXPOSURE_CACHE)
    uint slot = (gl_WorkGroupID.y * 128u + gl_WorkGroupID.x) * 64u + gl_LocalInvocationIndex;
    if (slot >= totalTickets) return;
    uint pixelID = pixels[slot];
    ip = ivec2(pixelID % uint(size.x), pixelID / uint(size.x));
#endif
    bool valid = all(lessThan(ip,size));
    uint id = uint(ip.x + ip.y * size.x);
#ifdef PASS_SELECT
    bool wanted = false;
    if (valid) wanted=needsRay(ip,size);
    queuePixel(wanted, id);
    return;
#endif
    if (!valid) return;
#if defined(PASS_BLUR_X) || defined(PASS_BLUR_Y)
    blurLobe(ip,size);
    return;
#endif
#ifdef PASS_OCCLUSION
    {
        ivec2 hp = ivec2(gl_GlobalInvocationID.xy);
        if (all(lessThan(hp, (size + 3) / 4))) occlusionPass(hp, size);
        return;
    }
#endif
#ifdef PASS_AIR
    {
        ivec2 lp = ivec2(gl_GlobalInvocationID.xy);
        if (all(lessThan(lp, imageSize(airOut)))) airPass(lp, size);
        return;
    }
#endif
#if defined(PASS_SURFACE) && defined(EXPOSURE_CACHE)
    if (id == 0u) {
        groupsX=128u;
        groupsY=1u;
        groupsZ=1u;
        totalTickets=0u;
    }
#endif
    vec3 x = lens[1].xyz, y = lens[2].xyz;
    vec2 uv = (vec2(ip) + sensor.xy - .5 * vec2(size)) / float(size.x);
    float px = 36. / lens[0].w / float(size.x);
    vec3 dp = lens[2].w * (x * sensor.z + y * sensor.w * .8);
    vec3 o = lens[0].xyz + dp;
    vec3 rd = lens[3].xyz + (x * uv.x - y * uv.y) * (36. / lens[0].w) - dp / max(.01,lens[1].w);
    vec3 d = normalize(rd);
#ifdef PASS_SURFACE
    seed = hash(id * 39983u + 123u + uint(firstSample));
    visibleFace = texelFetch(visibility,ip,0);
    visibleFace.w *= length(rd);
    evaluateSurface(ip,o,d,px);
#elif defined(PASS_RESOLVE)
    vec4 loaded = imageLoad(filmSample, ip);
    vec3 c = max(loaded.xyz, vec3(0.));
#if defined(EMBERS) || defined(MUZZLE_VOLUME)
    // Sparks and smoke end at the first surface. A pane has packed its two circles
    // into the distance: take it from the visibility pass instead.
    float reach = loaded.w < 0. ? texelFetch(visibility, ip, 0).w * length(rd) : loaded.w;
#endif
#ifdef EMBERS
    seed = hash(id * 25567u + 123u + uint(firstSample));
    c = embers(o,d,reach,c);
#endif
#ifdef MUZZLE_VOLUME
    c = jet(o,d,reach,c);
#endif
    if (bad3(loaded.xyz) || bad3(c)) {
        imageAtomicAdd(faults, ivec2(0), 1u);
        c = vec3(0.);
    }
    c *= min(1.,27. / max(.0001,peak(c)));
#ifdef DEPTH_LAYERS
    vec4 w = vec4(0.), n = vec4(0.), f = vec4(0.), s = vec4(0.);
    float coc = clamp(circle(loaded.w * dot(d, lens[3].xyz), px), -widest(size), widest(size)), pane = coc, share = 0.;
    if (loaded.w < 0.) {
        uint k = floatBitsToUint(loaded.w);
        share = float(k >> 22 & 127u) / 127.;
        pane = (float(k >> 11 & 2047u) - 1024.) / 1023. * widest(size);
        coc = (float(k & 2047u) - 1024.) / 1023. * widest(size);
    }
    if (firstSample == 0 || max(abs(coc), abs(pane)) > 1.) {
        if (firstSample > 0) n = imageLoad(nearSum, ip), f = imageLoad(farSum, ip), w = imageLoad(topSum, ip), s = imageLoad(spread, ip);
        fileLight(w, n, f, s, vec4(c * (1. - share), 1.), coc);
        // Light on the glass adds up and hides nearly nothing.
        if (share > 0.) fileLight(w, n, f, s, vec4(c * share, .03), pane);
        imageStore(topSum, ip, w);
        imageStore(nearSum, ip, n);
        imageStore(farSum, ip, f);
        imageStore(spread, ip, s);
    }
#endif
    float lum = lumin(c);
    vec4 prev = firstSample == 0 ? vec4(0.) : imageLoad(accum,ip);
    imageStore(accum, ip, prev + vec4(c, lum * lum));
#else
    uvec4 data = imageLoad(normals,ip);
    if (data.z == 0u) {
#if defined(PASS_DIRECT) && defined(EXPOSURE_CACHE)
        if (firstSample == 0) imageStore(response, ip, uvec4(0));
#endif
        return;
    }
    float t = uintBitsToFloat(data.z), fade;
    vec3 p = o + t*d;
    Surf m = readSurface(ip,data,fade);
    vec3 value = vec3(0.);
#ifdef PASS_DIRECT
#ifdef EXPOSURE_CACHE
    // Time variation of the lighting is an explicit cache invalidation.
    // The full material, occlusion boundaries and lens visibility are still
    // evaluated at each camera position. Do not retain transmission.
    bool reuse = firstSample != 0 && uniformLighting != 0 && m.trans == 0.;
    if (reuse) reuse = matchGloss(imageLoad(response, ip), m, t, value);
    if (!reuse) {
#ifdef FILM_LOOK
        ambientShade = occlusionAt(ip, dot(t * d, lens[3].xyz), m.albedo);
#endif
        vec2 xi = sequence(id, 2467u, vec2(.38839, .659389));
        value = illuminate(p,d,m,xi);
        if (m.trans == 0.) value += indirect(p,d,m);
        if (firstSample == 0)
            imageStore(response,ip,m.trans > 0. || bad3(value) ? uvec4(0)
                : recordGloss(clamp(value,0.,65504.),m,t,data.x));
    }
#else
    vec2 xi = sequence(id, 2467u, vec2(.38839, .659389));
    value = illuminate(p,d,m,xi);
#endif
#elif defined(PASS_PROBES)
    if (m.trans > 0.) return;
    value = indirect(p,d,m);
#elif defined(PASS_GLOSS)
    if (!glossy(m,d,vec3(1.),0)) return;
    vec2 xi = sequence(id, 3197u, vec2(.618033989, .41421356));
#ifdef EXPOSURE_CACHE
    if (m.trans == 0.) {
        vec2 grid = vec2(ip);
        xi = fract(mat2(.195323065, .929841220, .847491801, .766075492) * grid
                  + .031 * xi + vec2(.618033989,.41421356)*float(firstSample));
    }
#endif
    value = secondary(p,d,t,px,m,xi);
#ifdef EXPOSURE_CACHE
    // Bound a single reflected firefly before spreading it over the shutter.
    // 2*alpha times focal length estimates the lobe width on the sensor.
    // Preserve direct illumination, fine mirrors and transmitted paths.
    if (m.trans == 0.) {
        float a = m.rough*m.rough;
        float spread = 2.*a*lens[0].w/36.;
        float softer = smoothstep(.10,.50,spread);
        float y = lumin(value);
        float power = mix(.23, 3.2, softer)*smoothstep(.055,.175,m.rough);
        value *= (1. + power*.19)/(1. + power*y);
    }
    if (freshLobes != 0 && m.trans == 0.) {
        if (bad3(value)) {
            imageAtomicAdd(faults,ivec2(0),1u);
            value = vec3(0);
        }
        imageStore(response,ip,recordGloss(min(vec3(65504.),value),m,t,data.x));
        value = vec3(0.);
    }
#endif
#endif
    vec4 prev = imageLoad(filmSample,ip);
#if defined(PASS_GLOSS) && defined(DEPTH_LAYERS)
    // A pane has two depths: its own light and the view behind it. Pack the
    // pane's share and both circles; the sign tells it from a plain distance.
    if (through > 0.) {
        float own = lumin(prev.xyz + fade * onPane) / max(1e-6, lumin(prev.xyz + fade * value));
        float axial = dot(d, lens[3].xyz);
        vec2 c = clamp(vec2(circle(t * axial, px), circle(through * axial, px)) / widest(size), -1., 1.) * 1023. + 1024.;
        prev.w = uintBitsToFloat(0xA0000000u | uint(clamp(own, 0., 1.) * 127. + .5) << 22 | uint(c.x) << 11 | uint(c.y));
    }
#endif
    imageStore(filmSample,ip,vec4(prev.xyz + fade * value, prev.w));
#endif
#ifdef FORGE_COUNT_RAYS
    commitCounts();
#endif
}
