// SPDX-License-Identifier: MIT
// One projection per shutter sample. Keep the primary surface across
// lighting stages, without storing one layer per lamp or sample.
layout(rgba32ui, binding = 3) uniform uimage2D normals;
layout(r32ui, binding = 4) uniform uimage2D faults;
layout(rgba32ui, binding = 5) uniform uimage2D properties;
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

// Keep a separate random stream for each estimator. A different shadow
// algorithm must not rotate all the glossy lobes in the A/B comparison.
vec2 sequence(uint pixel, uint salt, vec2 stepSize) {
    seed = hash(pixel * 25567u + salt);
    vec2 pair = fract(square() + float(firstSample) * stepSize);
    seed = hash(seed + uint(firstSample) * 98377u);
    return pair;
}
bool bad3(vec3 c) { return any(isnan(c)) || any(isinf(c)); }
vec3 fillLight(Surf m) {
    return (m.albedo * (.99 - .63 * m.metal)) * mix(lens[10].rgb, lens[9].rgb, m.n.z * .45 + .55);
}
vec3 indirect(vec3 p, vec3 d, Surf m) {
    vec3 f = fresnel(mix(vec3(.04), m.albedo, m.metal), max(.0001, dot(-d, m.n)));
    return m.albedo * (1. - m.metal) * (1. - f) * bounceLight(p, m.n);
}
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
    if (firstSample == 0) {
        imageStore(ndBuffer, ip, nd);
        imageStore(albedoBuffer, ip, alb);
    }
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
            c += haze * (1. - fade);
            weight *= fade;
            float coc = lens[2].w * abs(1. / flight - 1. / lens[1].w) / px;
            nd = vec4(m.n, flight);
            alb = vec4(clamp(sqrt(m.albedo + .038) * .86 + .11, vec3(.18), vec3(1.)), min(40., coc));
            if (peak(m.emit) > .08 || m.trans > .01) alb.xyz = vec3(1.);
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
vec3 secondary(vec3 p, vec3 d, float dist, float px, Surf m, vec2 xi) {
    vec3 result = vec3(0.), weight = vec3(1.);
    bool underVisor = false;
    int shinyHits = 0;
    for (int stepId = 0; stepId < 4; ++stepId) {
        if (!glossy(m, d, weight, stepId)) break;
        vec3 o;
        float nv = max(dot(-d, m.n), .0001);
        if (m.trans > 0.) {
            if (m.type == 3.) {
                bool visor = m.metal > .61;
                float f = (visor ? .105 : .072) + .837 * pow5(1. - nv);
                float choice = clamp(.53 * f + .102, .105, .758);
                if (rn() < choice) {
                    vec3 r = reflect(d, m.n);
                    d = normalize(r + basis(r) * vec3(concentric(xi) * .009, 0.));
                    weight *= vec3(.731,.833,.967) * (f / choice);
                } else {
                    if (underVisor && visor) break;
                    underVisor = underVisor || visor;
                    weight *= (visor ? vec3(.578,.587,.675) : vec3(.871,.857,.937)) * ((1. - f)/(1. - choice));
                    d = normalize(mix(d, -m.n, .012));
                }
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
        if (peak(weight) < .016) break;
        for (int k = 0; k < 5; ++k) {
            Hit h = hitScene(o,d);
            if (underVisor && h.t > .42)
                return result + weight * vec3(.009, .014, .028);
            if (h.i < 0) return result + weight * atmosphere(d);
            dist += h.t;
            p = o + h.t * d;
#ifdef FORGE_COUNT_RAYS
            ++surfaces;
#endif
            m = surface(p, d, h, max(.00001,dist * px), shinyHits < 2);
            if (m.trans < .999) break;
            o = p + d * .00029;
        }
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
#ifdef EMBERS
    seed = hash(id * 25567u + 123u + uint(firstSample));
    c = embers(o,d,loaded.w,c);
#endif
#ifdef MUZZLE_VOLUME
    c = jet(o,d,loaded.w,c);
#endif
    if (bad3(loaded.xyz) || bad3(c)) {
        imageAtomicAdd(faults, ivec2(0), 1u);
        c = vec3(0.);
    }
    c *= min(1.,27. / max(.0001,peak(c)));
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
    imageStore(filmSample,ip,vec4(prev.xyz + fade * value, prev.w));
#endif
#ifdef FORGE_COUNT_RAYS
    commitCounts();
#endif
}
