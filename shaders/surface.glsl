#ifdef FILM_LOOK
// x: ambient occlusion, y: contact shadows, z: skin, w: uniform haze kept.
layout(location = 14) uniform vec4 filmLight;
// Skin (type 4) under one lamp: a red-weighted wrap gives the warm band at
// the terminator, and light that crosses thin tissue (ear, nose, the lit
// side of a shadow) comes back red instead of grey.
vec3 skinWrap(float nlm) {
    vec3 w = mix(vec3(.32), vec3(.37, .31, .28), filmLight.z);
    return .83 * max(vec3(nlm) + w, vec3(0.)) * (1.32 / (1. + w));
}
vec3 skinShadow(float visible) {
    vec3 floor3 = mix(vec3(.14), vec3(.165, .125, .112), filmLight.z);
    vec3 v = pow(vec3(clamp(visible, 0., 1.)), mix(vec3(1.), vec3(.84, 1., 1.07), filmLight.z));
    return mix(floor3, vec3(1.), v);
}
#endif
vec3 atmosphere(vec3 d) {
    vec3 c = mix(lens[5].rgb, lens[4].rgb, pow(sat(d.z * 1.72), .58));
    if (d.z < 0.)
        c = mix(c, lens[6].rgb * .58, smoothstep(0., .32, -d.z));
    float sun = max(0., dot(d, lens[11].xyz));
    if (lens[11].w > 0.) {
        c += lens[12].rgb * lens[11].w *
             (.44 * pow(sun, 16.) + 2.6 * pow(sun, 340.) + 7. * smoothstep(.99948, .99957, sun));
    }
    if (d.z > .005 && lens[6].w > .0) {
        vec3 p = vec3(d.xy / (d.z + .09), .713);
        p.x += lens[8].x * .024;
        float cloud = noise(p * 2.) * .61 + noise(p * 6.) * .29 + noise(p * 14.) * .1;
        c = mix(c, c * .41 + lens[5].rgb * .57,
                lens[6].w * smoothstep(.42, .71, cloud) * smoothstep(.0, .08, d.z));
    }
    return c * lens[5].w;
}
struct Surf {
    vec3 albedo, n, g, emit;
    float rough, metal, type, trans;
};
Surf surface(vec3 p, vec3 d, Hit h, float cone, bool detail) {
    Tri t = h.dyn ? tri1[h.i] : tri0[h.i];
    Data f = h.dyn ? data1[h.i] : data0[h.i];
    Material m = mat[f.id & 8191u];
    uint tint = f.id >> 13u;
    if (tint != 0u) {
        vec3 rgb = vec3(tint & 63u, (tint >> 6u) & 63u, (tint >> 12u) & 63u) / 63.;
        m.base.rgb *= rgb * rgb;
    }
    vec3 b = vec3(1. - h.uv.x - h.uv.y, h.uv);
    vec2 uv = f.a * b.x + f.b * b.y + f.c * b.z;
    vec3 g = normalize(cross(t.b - t.p, t.c - t.p));
    vec3 n = unpackN(t.an) * b.x + unpackN(t.bn) * b.y + unpackN(t.cn) * b.z;
    n = dot(n, n) < .04 ? g : normalize(n);
    if (dot(g, d) > 0.)
        g = -g;
    if (dot(g, n) < 0.)
        n = -n;
    float rough = m.glow.w, metal = m.base.w;
    vec3 albedo = m.base.rgb, emit = m.glow.xyz;
    float lod = log2(max(.02, cone * f.ratio * 870.));
    float trans = 0.;
    if (m.maps.x >= 0.) {
        vec4 v = texmap(m.maps.x, uv, lod);
        albedo *= pow(max(v.xyz, vec3(0)), vec3(2.2));
        if (m.surf.y > .001 && v.w < m.surf.y)
            trans = 1.;
    }
    if (m.maps.y >= 0.) {
        vec3 a = texmap(m.maps.y, uv, lod).xyz;
        albedo *= mix(1., a.r, .54);
        rough = clamp(a.g * .9 + .044, .1, .91);
        metal = clamp(a.b, 0., 1.);
    }
    if (m.maps.z >= 0. && detail) {
        vec2 x = f.b - f.a, y = f.c - f.a;
        vec3 ta = (t.b - t.p) * y.y - (t.c - t.p) * x.y;
        if (dot(ta, ta) > 1e-15) {
            float signT = x.x * y.y - y.x * x.y < 0. ? -1. : 1.;
            vec3 tangent = ta - n * dot(n, ta);
            tangent = dot(tangent, tangent) > 1e-16 ? normalize(tangent) * signT : basis(n)[0];
            vec3 binormal = cross(n, tangent) * signT;
            vec2 dn = (texmap(m.maps.z, uv, lod).xy * 2. - 1.) * m.surf.z;
            n = normalize(n + tangent * dn.x + binormal * dn.y);
        }
    }
    if (m.maps.w >= 0.)
        emit += pow(texmap(m.maps.w, uv, lod).rgb, vec3(2.2)) * max(.001, m.surf.w);
    if (m.surf.x == 9.) // a glow: only its emission counts
        trans = 1.;
    if (trans >= .999)
        return Surf(albedo, n, g, emit, rough, metal, m.surf.x, trans);
    float type = m.surf.x;
    if (type == 2.) { // etched and brushed metal
#ifdef EXPOSURE_CACHE
        // Projected tool marks follow the mesh rather than the world.
        float pitch = cone / max(.12, abs(dot(g,d)));
        float wear = h.dyn ? 0. : (noise(p*7.8)-.5)*.18 + (noise(p*23.)-.5)*.11 + (noise(p*68.)-.5)*.033;
        float mark = (noise(vec3(uv.y*52., 3.*cos(6.2831853*uv.x),3.*sin(6.2831853*uv.x))) - .5)
                    * (1.-smoothstep(.15,.80,pitch * f.ratio * 52.));
        albedo *= .976 + wear + .04 * mark;
        rough = clamp(rough*(1.015 -.45*wear) + .036*mark,.09,.75);
        n = normalize(n + basis(n)[0] * (.006 * mark));
#else
        vec3 loc = p * vec3(142, 68, 124);
        float patina = noise(p * 7.8) * .58 + noise(p * 23.) * .31 + noise(loc) * .11;
        float brush = noise(p * vec3(11, 17, 574));
        albedo *= .71 + .51 * patina;
        rough = clamp(rough * (1.34 - .72 * patina) + .109 * (brush - .5), .09, .75);
        n = normalize(n + vec3(.018 * (noise(loc) - .5), 0, .028 * (brush - .5)));
#endif
    } else if (type == 3.) { // dark glass
        trans = .82;
    } else if (type == 4.) { // warm skin
        albedo *= vec3(1.16, 1.04, 1.);
        rough = .52;
    } else if (type == 5.) { // backlit fog or flame
        float a = noise((p - vec3(0, 0, lens[8].x * .64)) * 8.6);
        emit *= .37 + 1.6 * a;
    } else if (type == 6.) { // wet street
        float wet = lens[7].x * mix(.24, 1., smoothstep(.28, .65, noise(p * 1.9)));
#ifdef MATERIAL_DETAIL
        // Water sits on the level parts of the street. Preserve the dry joints.
        float level = smoothstep(.86, .997, g.z);
        float patches = noise(p * vec3(.692, 1.116, 1.));
        patches += .19 * (noise(p * 6.45) - .49) + .046 * (noise(p * 31.4) - .51);
        float mask = level * smoothstep(.23, .68, lens[7].x) * smoothstep(.481, .594, patches);
        wet = mix(wet, .975, mask);
        wet *= mix(.67, 1., level);
        rough = mix(rough, .104, wet);
        albedo *= 1. - wet * .396;
        metal += wet * .158;
        n = normalize(mix(n, g, mask * .736));
#else
        rough = mix(rough, .14, wet);
        albedo *= 1. - wet * .28;
        metal += wet * .12;
#endif
    } else if (type == 7.) {
        trans = .64;
    } else if (type == 8.) {
        float r = noise(p * vec3(.75, 1, 1.2)) * .67 + noise(p * 2.7) * .21 + noise(p * 13.) * .12;
        emit *= mix(.47, 1.34, smoothstep(.31, .67, r));
    }
#ifdef MATERIAL_DETAIL
    if (type == 12. && detail && g.z > .95) {
        // Four travelling gravity waves. Differentiate their heights directly
        // and attenuate wavelengths smaller than this ray's footprint.
        vec4 kx = vec4(3.2, -8.8, 24.7, -47.7);
        vec4 ky = vec4(7.5, 14.2, 31.7, 77.3);
        vec4 k = sqrt(kx * kx + ky * ky);
        vec4 phase = kx * p.x + ky * p.y - sqrt(9.81 * k) * lens[8].x;
        vec4 slope = cos(phase) * vec4(.0035, .0018, .00052, .00021) / (1. + k * k * cone * cone);
        n = normalize(n - vec3(dot(kx, slope), dot(ky, slope), 0.));
    }
    if (type == 10. && detail) {
        // UV-space warp and weft ride with the skeleton. Attenuate near Nyquist.
        float span = cone * f.ratio;
        float amp = (1. - metal) * (1. - smoothstep(.000251, .00162, span));
        vec2 a = uv * vec2(2161.8, 2012.6);
        float weave = sin(a.x + sin(2. * a.y) * .71) * cos(a.y + .64 * sin(2. * a.x));
        albedo *= 1. + .059 * amp * weave;
        rough = clamp(rough * (1. + .097 * amp * weave), .196, .845);
    }
    if (type == 11.)
        rough = mix(rough, .317, .72);
#endif
#if defined(MATERIAL_DETAIL) && defined(FILM_LOOK)
    if (type == 11.) {
        // Strands along the UV chart of a textured hair card or cap. The finest
        // filaments fade before they can ring or shimmer at a distance.
        if (detail && m.maps.x>=0.) {
            vec2 e0=f.b-f.a,e1=f.c-f.a;
            vec3 da=(t.b-t.p)*e1.y-(t.c-t.p)*e0.y;
            float span=cone*f.ratio;
            float broad=1.-smoothstep(.00088,.0046,span);
            float fine=1.-smoothstep(.00022,.00097,span);
            da-=n*dot(da,n);
            if(dot(da,da)>1.e-14){
                vec3 tangent=normalize(da)*sign(e0.x*e1.y-e0.y*e1.x);
                float fil=uv.x+.0035*sin(26.0*uv.y+uv.x*10.)+.0006*cos(uv.y*82.+uv.x*47.);
                float ramp=sin(784.*fil+.51*sin(19.*uv.y))*.62+.48*sin(1549.*fil);
                float wool=sin(fil*3229.4+sin(fil*1789.4+3.1*uv.y))+.66*sin(fil*4914.7);
                n=normalize(n+tangent*(.048*ramp*broad+.036*wool*fine));
                float ash=.062*ramp*broad+.068*wool*fine;
                albedo*=clamp(vec3(1.+ash)+vec3(.025,.01,-.014)*ramp*broad,.761,1.22);
                rough=clamp(rough+.186*ash,.22,.52);
            }
        }
    }
    if(type==4. && detail && m.maps.x>=0.){
        float fine=1.-smoothstep(.00027,.00126,cone*f.ratio);
        float pore=noise(vec3(uv*658.,13.4))-.5;
        float warmth=noise(vec3(uv*54.,35.2))-.5;
        albedo*=vec3(1.)+warmth*vec3(.10,.024,.021)+fine*pore*.087;
        rough=clamp(.507+.069*warmth+.13*fine*pore,.31,.627);
    }
#endif
    if (dot(n, d) > -.02)
        n = normalize(n + g * (.024 + dot(n, d)));
    return Surf(albedo, n, g, emit, clamp(rough, .065, .96), sat(metal), type, trans);
}
float pow5(float v) {
    return v * v * v * v * v;
}
vec3 fresnel(vec3 base, float a) {
    return base + (1. - base) * pow5(1. - sat(a));
}
#ifdef GGX_VISIBLE
// Stretch the local view direction into the unit hemisphere, sample its projected disk,
// and unstretch to sample the visible distribution of an isotropic GGX microsurface.
vec3 visibleHalf(vec3 v, vec3 n, float a, vec2 xi) {
    mat3 Q = basis(n);
    vec3 wo = transpose(Q) * v;
    vec3 v0 = normalize(vec3(a * wo.xy, max(wo.z, .0002)));
    float r2 = dot(v0.xy, v0.xy);
    vec3 t0 = r2 > 1.e-8 ? vec3(-v0.y, v0.x, 0.) * inversesqrt(r2) : vec3(1, 0, 0);
    vec3 t1 = cross(v0, t0);
    vec2 p = concentric(xi);
    p.y = mix(sqrt(max(0., 1. - p.x * p.x)), p.y, .5 * (1. + v0.z));
    vec3 h = t0 * p.x + t1 * p.y + v0 * sqrt(max(0., 1. - dot(p, p)));
    return Q * normalize(vec3(a * h.xy, max(h.z, .00002)));
}
float smithTransfer(float nv, float nl, float alpha) {
    float a2 = alpha * alpha;
    float v = sqrt(max(1.e-8, 1. + a2 * (1. / max(1.e-8, nv * nv) - 1.)));
    float l = sqrt(max(1.e-8, 1. + a2 * (1. / max(1.e-8, nl * nl) - 1.)));
    return (1. + v) / (v + l);
}
#endif
#ifdef FORGE_NEGATIVE
// Tag the actual weighted-reservoir winner. Recording consumes no random numbers.
int selectedLamp = -1;
vec3 contributionA, contributionB, contributionGlow;
void recordLamp(vec3 energy) {
    if (selectedLamp < 0)
        return;
    uint bit = 1u << uint(selectedLamp);
    if ((GROUP_A & bit) != 0u)
        contributionA += energy;
    if ((GROUP_B & bit) != 0u)
        contributionB += energy;
}
#endif
vec3 direct(vec3 p, vec3 v, Surf s, vec2 xi) {
    vec3 n = s.n;
    vec3 refl = reflect(-v, n);
    float nv = max(dot(n, v), .002);
    vec3 F = mix(vec3(.042), s.albedo, s.metal);
    vec3 chosen = vec3(0);
    int slot = -1;
    float range = 0.;
    vec3 dir = vec3(0);
    float total = 0., ww = 0.;
    int nl = int(lens[8].z);
#ifdef FORGE_COUNT_RAYS
    lamps += uint(nl);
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
        total += wt;
        float draw = rn();
        if (slot < 0 || draw * total < wt) {
            chosen = c;
            ww = wt;
            slot = i;
            dir = axis;
            range = radius;
        }
    }
#ifdef FORGE_NEGATIVE
    selectedLamp = slot;
#endif
    if (slot < 0)
        return vec3(0);
    Light ls = light[slot];
    vec3 disp;
    if (dot(ls.r.xyz, ls.r.xyz) > .0000001) {
        disp = ls.r.xyz * (2. * xi.x - 1.) + ls.u.xyz * (2. * xi.y - 1.);
    } else
        disp = basis(normalize(dir)) * vec3(concentric(xi) * range, 0.);
    vec3 ray = dir + disp;
    float dist = length(ray);
    vec3 shift = p + s.g * (.00032 + .000002 * length(p));
#ifdef TINTED_SHADOW
    filterLight = vec3(1.);
#endif
    bool shade = blocked(shift, ray / dist, max(.0002, dist - .0007));
#ifdef FORGE_COUNT_RAYS
    ++shadowRays;
    occluded += uint(shade);
#endif
#ifdef TINTED_SHADOW
    if (!shade)
        chosen *= filterLight;
#endif
#ifdef FILM_LOOK
    if (s.type == 4.)
        return chosen * (total / max(ww, 1e-7)) * skinShadow(shade ? 0. : 1.);
#endif
    return chosen * (total / max(ww, 1e-7)) * (shade ? (s.type == 4. ? .14 : .015) : 1.);
}
