// Conservative lens + image footprint. One invocation for a tile of primaries.
// Descriptors are rebuilt on every shutter step. No reuse across camera motion.
// A tile which cannot be proven complete stores -2 and uses the original walk.
// For each triangle only one index is cached. All barycentrics, depth, normals,
// textures, shadows and subsequent paths are still evaluated on live rays.
layout(r32i, binding = 3) writeonly uniform iimage2D hints;
const int CAP = 8;

vec3 magnCross(vec3 a, vec3 b) {
    return abs(a.yzx * b.zxy) + abs(a.zxy * b.yzx);
}
float coverBox(Node n, vec3 o, vec3 u, vec3 rangeOri, vec3 rangeRay, float last) {
    vec3 v = sign(u);
    vec3 a = (n.lo - o) * v;
    vec3 b = (n.hi - o) * v;
    vec3 lo = min(a, b) - rangeOri;
    vec3 hi = max(a, b) + rangeOri;
    vec3 mn = abs(u) - rangeRay;
    vec3 mx = abs(u) + rangeRay;
    // An axis whose bundle straddles zero cannot tighten the interval.
    vec3 en = mix(vec3(-INF), lo / max(mx, vec3(.0000001)), greaterThan(mn, vec3(1e-7)));
    vec3 ex = mix(vec3(INF), hi / max(mn, vec3(.0000001)), greaterThan(mn, vec3(1e-7)));
    float i = max(0., max(en.x, max(en.y, en.z)));
    // Leave room for rounding on both faces of a nearly tangent box.
    i = max(0., i - abs(i) * 4.768372e-7);
    float j = min(last, min(ex.x, min(ex.y, ex.z)));
    j += abs(j) * 4.768372e-7;
    return i <= j ? i : INF;
}
// Conservative interval bounds for the same non-culling Moller test.
// The affine ray direction need not be normalized here, since it is only
// used to rank possible hits. Absolute perturbations cover the full lens.
bool plausible(Tri f, vec3 o, vec3 d, vec3 ro, vec3 rd, inout float stop, out float nearHit) {
    nearHit = 0.;
    vec3 edge1 = f.b - f.p, edge2 = f.c - f.p;
    vec3 s = o - f.p, g = cross(d, edge2), q = cross(s, edge1);
    float det = dot(edge1, g), m = abs(det), k = sign(det);
    vec3 dg = magnCross(rd, edge2), dq = magnCross(ro, edge1);
    float errD = dot(abs(edge1), dg) + .000008 * dot(abs(edge1), magnCross(d, edge2)) + 1.e-10;
    if (m <= errD)
        return true; // Ambiguous determinant: retain the candidate.
    float u = k * dot(s, g), v = k * dot(d, q), t = k * dot(edge2, q);
    float eu = dot(abs(s), dg) + dot(ro, abs(g) + dg) + .00001 * dot(abs(s), magnCross(d, edge2)) + 1.e-9;
    float ev = dot(abs(d), dq) + dot(rd, abs(q) + dq) + .00001 * dot(abs(d), magnCross(s, edge1)) + 1.e-9;
    float et = dot(abs(edge2), dq) + .00001 * dot(abs(edge2), magnCross(s, edge1)) + 1.e-9;
    if (u + eu < 0. || v + ev < 0. || u + v - eu - ev > m + errD || t + et < 0.)
        return false;
    nearHit = (t - et) / (m + errD);
    if (nearHit > stop)
        return false;
    if (u > eu && v > ev && u + v + eu + ev < m - errD && nearHit > .001)
        stop = min(stop, (t + et) / (m - errD) + .001);
    return true;
}
void makeTile(vec3 o, vec3 d, vec3 ro, vec3 rd, ivec2 start) {
    int at = 0, st[44], sz = 0, num = 0;
    int list[CAP];
    float nearHits[CAP];
    float limit = INF;
    for (int k = 0; k < 640; k++) {
        Node r = node0[at];
        if (coverBox(r, o, d, ro, rd, limit) < INF) {
            int token = subtree(r, at);
            if (token >= 0) {
                Node left = node0[token];
                Node right = node0[token + 1];
                float a = coverBox(left, o, d, ro, rd, limit), b = coverBox(right, o, d, ro, rd, limit);
                if (min(a, b) < INF) {
                    if (max(a, b) < INF) {
                        if (sz >= 44) {
                            imageStore(hints, start, ivec4(-2));
                            return;
                        }
                        st[sz++] = token + int(b >= a);
                    }
                    at = token + int(b < a);
                    continue;
                }
            } else {
                if ((token & 0x40000000) != 0) {
                    imageStore(hints, start, ivec4(-2));
                    return;
                }
                int first = token & 0xffffff, ct = (token >> 24) & 63;
                for (int j = first; j < first + ct; ++j) {
                    Tri f = faceAt(false, j);
                    float nearHit;
                    if (!plausible(f, o, d, ro, rd, limit, nearHit))
                        continue;
                    if (num >= CAP) {
                        imageStore(hints, start, ivec4(-2));
                        return;
                    }
                    list[num] = j;
                    nearHits[num++] = nearHit;
                }
            }
        }
        if (sz == 0) {
            int sole = -1;
            for (int a = 0; a < num; ++a)
                if (nearHits[a] <= limit) {
                    if (sole >= 0) {
                        sole = -2;
                        break;
                    }
                    sole = list[a];
                }
            imageStore(hints, start, ivec4(sole));
            return;
        }
        at = st[--sz];
    }
    imageStore(hints, start, ivec4(-2));
}
void main() {
    ivec2 extent = imageSize(accum);
    ivec2 tile = ivec2(gl_GlobalInvocationID.xy);
    ivec2 base = tile * TILING;
    if (any(greaterThanEqual(base, extent)))
        return;
    ivec2 start = tile;
    vec3 o = lens[0].xyz, X = lens[1].xyz, Y = lens[2].xyz, Z = lens[3].xyz;
    vec2 q = (vec2(base) + .5 * float(TILING) - .5 * vec2(extent)) / float(extent.x);
    q.y = -q.y;
    vec3 d = Z + (X * q.x + Y * q.y) * (36. / lens[0].w);
    vec3 aperture = abs(lens[2].w) * (abs(X) + abs(Y) * .8);
    vec3 ro = aperture + .00005 * (vec3(1.) + abs(o));
    vec3 rd = (abs(X) + abs(Y)) * ((.50005 * float(TILING)) * 36. / lens[0].w / float(extent.x)) +
              aperture / max(.01, lens[1].w) + .00002 * (vec3(1.) + abs(d));
    makeTile(o, d, ro, rd, start);
}
