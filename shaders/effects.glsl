#ifdef HORIZON
// The set and camera are close to the lens. For large deflections sample a
// separate sky at infinity so the ray cannot return through the nearby set.
vec3 farSky(vec3 d) {
    vec3 field = d * 14.;
    float dust = .62 * noise(field) + .27 * noise(field * 2.71) + .11 * noise(field * 7.79);
    vec3 sky = mix(lens[4].rgb, lens[5].rgb, .17 + .53 * dust);
    float lane = dot(d, normalize(vec3(.58, -.12, .94))) - .04;
    sky += vec3(.044, .058, .108) * exp(-18. * abs(lane)) * smoothstep(.34, .78, dust);
    // A sparse 3D grid avoids a pole singularity or a seam in the image.
    vec3 p = d * 68.;
    uvec3 cell = uvec3(ivec3(floor(p)));
    uint key = hash(cell.x * 8137u + cell.y * 3571u + cell.z * 113u);
    vec3 offset = .15 + .7 * vec3(key & 255u, (key >> 8u) & 255u, (key >> 16u) & 255u) / 255.;
    vec3 delta = fract(p) - offset;
    float star = exp(-128. * dot(delta, delta)) * pow(float(key >> 24u) / 255., 5.);
    return sky + star * vec3(.59, .74, 1.);
}
// In scene units R is the apparent capture radius. Integrate in its meridional
// plane. Radiation from both crossings of the disk is collected in path order.
vec3 fall(vec3 p, float strength) {
    float ir = inversesqrt(max(.008, dot(p, p))), sq = ir * ir;
    return -strength * sq * sq * ir * p;
}
bool bend(inout vec3 o, inout vec3 d, float opaque, inout vec3 col, inout vec3 weight, inout float flight,
          inout vec4 geom, inout vec4 ac, inout bool primary) {
    vec3 C = lens[13].xyz;
    float R = lens[13].w;
    if (R < .001)
        return false;
    vec3 L = C - o;
    float s = dot(d, L);
    if (s < .0 || opaque < s - R * .418)
        return false;
    vec3 bias = d * s - L;
    float b = length(bias) / R;
    if (b > 6.1)
        return false;
    float power = lens[14].w, th = lens[15].x;
    vec3 axis = lens[14].xyz;
    vec3 ax = dot(axis, axis) > 1e-14 ? normalize(axis) : vec3(0., 0., 1.);
    vec3 reference = abs(ax.y) > .999 ? vec3(1., 0., 0.) : vec3(0., 1., 0.);
    vec3 ex = normalize(cross(ax, reference));
    vec3 ey = cross(ax, ex);
    float z = min(5.62, s / R);
    vec3 p = bias / R - d * z, dir = d;
    float J = dot(cross(p, dir), cross(p, dir));
    float strength = .57735026919 * J;
    float rStart = inversesqrt(max(dot(p, p), .01));
    float apparent = b * inversesqrt(max(.21, 1. - .38490017946 * J * rStart * rStart * rStart));
    float transmission = 1., height = dot(ax, p);
    vec3 rad = vec3(.0);
    bool capture = false;
    for (int l = 0; l < 56; l++) {
        float r2 = max(.012, dot(p, p)), ir = inversesqrt(r2), r = r2 * ir;
        if (r < .412) {
            capture = true;
            break;
        }
        if (l > 1 && r > 6.6 && dot(dir, p) > .0)
            break;
        // Three acceleration evaluations keep the critical orbit stable at the edge.
        float dt = clamp(.19 * r, .062, 1.05), dt2 = dt * dt;
        vec3 a0 = fall(p, strength);
        vec3 a1 = fall(p + dir * (dt * .5) + a0 * (dt2 * .125), strength);
        vec3 a2 = fall(p + dir * dt + a1 * (dt2 * .5), strength);
        vec3 endP = p + dt * dir + (dt2 / 6.) * (a0 + 2. * a1);
        dir += (dt / 6.) * (a0 + 4. * a1 + a2);
        float endH = dot(endP, ax);
        if (height * endH <= 0.) {
            vec3 touch = mix(p, endP, clamp(abs(height) / max(.0001, abs(height - endH)), .0, 1.));
            float r0 = length(touch);
            if (r0 > .83 && r0 < 4.2) {
                vec2 uv = vec2(dot(touch, ex), dot(touch, ey));
                vec2 unitUV = uv / max(r0, .001);
                float a = atan(unitUV.y, unitUV.x) + th / (r0 * .693 + .11) + r0 * 1.17;
                vec3 loc = vec3(vec2(cos(a), sin(a)) * r0 * 1.349, r0 * 4.);
                float density = .61 * noise(loc) + .276 * noise(loc * 2.9) + .114 * noise(loc * 8.199);
                float strand = sin((r0 + (.061 * density)) * 28. + 2. * sin(4.513 * r0) + .183 * cos(a * 7.));
                float bands = .52 + .28 * strand + .20 * sin((r0 + .077 * density) * 91.73);
                float body = smoothstep(.83, 1.18, r0) * (1. - smoothstep(1.34, 4.2, r0));
                float visibility = clamp(body * (.18 + bands * .582 + density * .45) * power, 0., .986);
                float shift = clamp(dot(normalize(cross(touch, ax)), -normalize(dir)), -1., 1.);
                float temp =
                    clamp(1.36 - .473 * r0 + .142 * shift + .512 * (density - .51) + .14 * bands, .0, 1.);
                vec3 hot = mix(vec3(.924, .123, .007), vec3(1., .468, .044), smoothstep(.0, .63, temp));
                hot = mix(hot, vec3(1., .926, .678), smoothstep(.621, 1., temp));
                hot *= exp2(1.078 * shift + .22) * (1.08 + temp * temp * 2.79) *
                       (.207 + 1.317 * density + bands * .447);
                rad += transmission * visibility * hot;
                transmission *= 1. - visibility;
            }
        }
        height = endH;
        p = endP;
    }
    float rim = exp(-106. * abs(apparent - 1.003)) + .224 * exp(-23. * abs(apparent - 1.012));
    rad += power * rim * vec3(12.74, 8.094, 3.124);
    float cut = 1. - smoothstep(4.53, 6.1, b);
    rad += vec3(.044, .018, .002) * power * cut * exp(-1.252 * abs(b - 1.));
    col += weight * rad;
    if (primary && (capture || transmission < .352 || rim > .081)) {
        float coc =
            lens[2].w * abs(1. / max(.031, s) - 1. / lens[1].w) * lens[0].w * float(imageSize(accum).x) / 36.;
        geom = vec4(-d, s);
        ac = vec4(sqrt(clamp(rad * .21 + .021, .0, 1.)), min(40., coc));
        primary = false;
    }
    if (capture) {
        weight = vec3(.0);
        return true;
    }
    weight *= transmission;
    dir = normalize(dir);
    vec3 tangent = p - dir * max(0., dot(p, dir));
    d = normalize(mix(d, dir, cut));
    if (lens[15].y > .5) {
        float distant = 1. - smoothstep(2.94, 4.12, b);
        col += weight * distant * farSky(d);
        weight *= 1. - distant;
    }
    o = C + mix(bias, R * tangent, cut);
    flight += s;
    return true;
}
#endif
#ifdef EMBERS
// Participating medium in world space with a moving source and persistent fuel on the street.
float whorl(vec3 p) {
    float q = noise(p) * .531;
    p = mat3(.827, -.476, .298, .128, .666, .742, -.545, -.575, .612) * p;
    q += noise(2.07 * p) * .268;
    q += noise(p.zxy * 4.179) * .137;
    q += noise(p.yzx * 8.371) * .064;
    return q;
}
vec2 interval(vec3 ro, vec3 rd, vec3 b, vec3 t) {
    vec3 x = (b - ro) / (rd + vec3(1.e-19));
    vec3 y = (t - ro) / (rd + vec3(1.e-19));
    vec3 l = min(x, y), g = max(x, y);
    return vec2(max(l.z, max(l.x, l.y)), min(g.z, min(g.x, g.y)));
}
float firebed(vec3 p, vec3 lead, float tm) {
    vec3 d = p - lead;
    float back = -d.y;
    float w = .327 + .294 * smoothstep(.15, 2.4, back) + .146 * cos(p.y * 4.32);
    vec3 a = p * vec3(3.21, 2.545, 2.136);
    a.z -= tm * 3.64;
    a.y += tm * .715;
    float swirl = noise(a * .88);
    float x = (d.x + .237 * (swirl - .5) + .113 * sin(2.64 * p.y + tm * 2.71)) / w;
    float height = .341 + .689 * swirl + (.33 + .17 * sin(a.y * 1.07)) * smoothstep(.15, 2., back);
    float f = .93 - .41 * x * x - p.z / height;
    f -= max(0., -.073 - back) * 2.65 + .127 * max(0., back - 6.1);
    if (f < -.61)
        return -1.;
    float n = whorl(a + swirl * vec3(.4, .69, .47));
    return f + 1.691 * (n - .511);
}
float firecrest(vec3 p, vec3 h, float tm) {
    vec3 u = (p - h) * vec3(4.01, 1.05, 3.407);
    float q = -u.y;
    float v = u.z - q * .783;
    float core = 1. - u.x * u.x * .717 - v * v * .43 - q * q * .327 - max(0., -q) * 5.1;
    if (core < -.853)
        return -1.;
    float n = whorl((p - h) * vec3(5.444, 3.877, 4.125) + vec3(0, tm * 4.31, -tm * 3.52));
    return core + 1.871 * (n - .52);
}
vec3 embers(vec3 o, vec3 d, float distanceToSurface, vec3 beneath) {
    vec3 h = lens[13].xyz, lead = lens[14].xyz;
    vec2 hits = interval(o, d, lead + vec3(-1.39, -9.6, -.12), lead + vec3(1.39, 1.33, 3.2));
    float lo = max(.0001, hits.x), hi = min(distanceToSurface, hits.y);
    if (hi <= lo)
        return beneath;
    float dt = clamp((hi - lo) / 38., .025, .126);
    float j = lo + rn() * dt;
    float trans = 1., tm = lens[8].x * .877;
    vec3 add = vec3(0.);
    for (int i = 0; i < 55; i++) {
        if (j > hi || trans < .0085)
            break;
        vec3 p = o + d * j;
        float a = firebed(p, lead, tm);
        if (p.y > h.y - 2.37 && p.z > h.z - .44)
            a = max(a, firecrest(p, h, tm));
        float density = .68 * smoothstep(-.279, .367, a) + smoothstep(.25, .78, a) * 1.671;
        float temp = smoothstep(-.143, .93, a);
        vec3 tint = mix(vec3(.027, .024, .036), vec3(7.074, .34, .036), smoothstep(-.136, .343, a));
        tint = mix(tint, vec3(13.45, 3.492, .071), smoothstep(.253, .662, temp));
        tint = mix(tint, vec3(18., 12.217, 4.092), smoothstep(.692, .985, temp));
        float alpha = 1. - exp(-density * dt * 5.182);
        add += tint * alpha * trans;
        trans *= 1. - alpha;
        j += dt;
    }
    return beneath * trans + add * .789;
}
#endif
#ifdef MUZZLE_VOLUME
// A rapidly expanding luminous cone and four radial exhaust ports. Ray length and
// geometry occlusion are evaluated per optical sample, including the bullet.
vec3 jet(vec3 o, vec3 d, float distanceToSurface, vec3 base) {
    float fade = lens[14].w;
    if (fade < .005)
        return base;
    vec3 axis = lens[15].xyz;
    float age = lens[15].w;
    vec3 at = lens[14].xyz;
    mat3 B = basis(axis);
    vec3 ro = transpose(B) * (o - at), rd = transpose(B) * d;
    float radius = mix(.584, .935, 1. - exp(-age * 48.));
    vec3 delta = ro - vec3(0, 0, .37);
    float hh = dot(delta, rd);
    float discr = hh * hh - dot(delta, delta) + radius * radius;
    if (discr < 0.)
        return base;
    float lo = max(.00001, -hh - sqrt(discr)), hi = min(distanceToSurface, -hh + sqrt(discr));
    if (hi <= lo)
        return base;
    float stride = clamp((hi - lo) / 47., .0048, .032);
    float dist = lo + rn() * stride;
    vec3 L = vec3(0);
    float gate = 1.;
    float span = .48 + .53 * smoothstep(.0, .053, age);
    for (int k = 0; k < 51; k++) {
        if (dist >= hi || gate < .006)
            break;
        vec3 p = ro + rd * dist;
        dist += stride;
        float z = p.z / span;
        if (z < -.037 || z > 1.17)
            continue;
        float r = length(p.xy);
        if (r > .367)
            continue;
        vec3 box = p * vec3(10., 10., 5.8) - vec3(.11, .391, age * 27.);
        float n = .743 * noise(box) + .257 * noise(box * 2.961);
        float rq = .043 + .207 * max(z, 0.) - .177 * z * z;
        float flank = r / max(.012, rq);
        float shock = 1. - abs(z - .303) * 2.9;
        float c = .83 - .44 * z + .126 * sin(z * 31. + n * 3.1) - flank;
        c += .954 * (n - .47);
        vec2 blades = abs(p.xy);
        float rim = max(blades.x, blades.y);
        float q = min(blades.x, blades.y);
        float port = .94 - 65. * q - abs(rim - .036 - .94 * p.z) * 21. - 3.2 * p.z + .84 * (n - .5);
        float shell = .6 - 3.8 * abs(1.11 - flank) + .64 * (n - .56) + .19 * shock;
        float drop = smoothstep(-.032, .073, z) * (1. - smoothstep(.59, 1.095, z));
        float core = (smoothstep(-.19, .483, c) + smoothstep(-.12, .73, port)) * drop;
        float gas = smoothstep(-.17, .71, shell) * drop;
        float alpha = 1. - exp(-stride * fade * (17.24 * core + 3.46 * gas));
        vec3 tint = mix(vec3(.166, 1.092, 2.371), vec3(.967, 4.361, 8.802), gas);
        tint = mix(tint, vec3(13.415, 10.384, 5.156), smoothstep(.03, 1.02, core));
        L += gate * tint * alpha;
        gate *= 1. - alpha;
    }
    return base * gate + L;
}
#endif
