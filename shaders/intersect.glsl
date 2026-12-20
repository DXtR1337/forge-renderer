// Near an edge, project along the dominant ray axis before testing its sides.
// See Woop, Benthin and Wald, JCGT 2013. Distances still use the original
// intersection. The projection is still subject to floating-point rounding.
#ifndef QUICK_EDGES
bool seamSides(vec3 o, vec3 d, Tri f) {
    vec3 ad = abs(d);
    int k = ad.x > ad.y ? (ad.x > ad.z ? 0 : 2) : (ad.y > ad.z ? 1 : 2);
    int i = (k + 1) % 3, j = (i + 1) % 3;
    precise vec3 a = f.p - o, b = f.b - o, c = f.c - o;
    precise vec2 D = vec2(d[i], d[j]);
    precise vec2 A = vec2(a[i], a[j]) * d[k] - D * a[k];
    precise vec2 B = vec2(b[i], b[j]) * d[k] - D * b[k];
    precise vec2 C = vec2(c[i], c[j]) * d[k] - D * c[k];
    precise float ab = A.x * B.y - A.y * B.x;
    precise float bc = B.x * C.y - B.y * C.x;
    precise float ca = C.x * A.y - C.y * A.x;
    float l = min(ab, min(bc, ca)), h = max(ab, max(bc, ca));
    return (l >= 0. && h > 0.) || (h <= 0. && l < 0.);
}
#endif
#if defined(PACKED_LEAVES) && !defined(LOCAL_STACK)
// GLSL globals are private per invocation unless explicitly marked shared.
// Camera, bounce and shadow walks are sequential and never recursive. Reuse
// one scratch stack across calls, with a fresh top on every entry.
int stack[44];
#endif
bool walk(vec3 o, vec3 d, bool dynamic, bool shadow, inout Hit h) {
    vec3 padding;
    vec3 inv = reciprocalDirection(d, padding);
#if !defined(PACKED_LEAVES) || defined(LOCAL_STACK)
    int stack[44];
#endif
    int top = 0, ix = 0;
    Node root = dynamic ? node1[0] : node0[0];
    if (bound(root, o, inv, padding, h.t) == INF)
        return false;
    ix = subtree(root, 0);
    // Each child is visited at most once. The host bounds the tree depth at 43.
    for (;;) {
        if (ix >= 0) {
            Node l = dynamic ? node1[ix] : node0[ix];
            Node r = dynamic ? node1[ix + 1] : node0[ix + 1];
            float a = bound(l, o, inv, padding, h.t), b = bound(r, o, inv, padding, h.t);
            if (min(a, b) < INF) {
                int u = subtree(l, ix), v = subtree(r, ix + 1);
                bool flip = b < a;
                if (max(a, b) < INF)
                    stack[top++] = flip ? u : v;
                ix = flip ? v : u;
                continue;
            }
        } else {
            int begin = ix & 0xffffff, ct = (ix >> 24) & 63;
            if ((ix & 0x40000000) != 0) {
                int fallback = ix & 0x3fffffff;
                Node z = dynamic ? node1[fallback] : node0[fallback];
                begin = z.first;
                ct = z.count;
            }
            for (int a = begin; a < begin + ct; a++) {
                Tri f = faceAt(dynamic, a);
                vec3 edge1 = f.b - f.p, edge2 = f.c - f.p;
                vec3 g = cross(d, edge2);
                float det = dot(edge1, g);
                vec3 s = o - f.p;
                if (abs(det) < 1e-25)
                    continue;
                float invDet = 1. / det;
                float u = dot(s, g) * invDet;
                vec3 q = cross(s, edge1);
                float v = dot(d, q) * invDet;
                float t = dot(edge2, q) * invDet;
                if (!(t > .000055 && t < h.t))
                    continue;
                bool inside = min(u, v) >= 0. && u + v <= 1.;
#ifndef QUICK_EDGES
                if (min(min(abs(u), abs(v)), abs(1. - u - v)) <= .00001)
                    inside = seamSides(o, d, f);
#endif
                if (inside) {
                    if (shadow) {
// Check the 2 flags stored alongside the flat shading normal before touching any textures.
#ifdef CUTOUT_SHADOW
                        if ((flagsAt(dynamic, a, f) & 0x80000000u) != 0u) {
                            Data tag = attributesAt(dynamic, a);
                            Material mask = mat[tag.id & 8191u];
                            vec2 uv = tag.a * (1. - u - v) + tag.b * u + tag.c * v;
                            if (texmap(mask.maps.x, uv, -3.).a < mask.surf.y)
                                continue;
                        }
#endif
#ifdef TINTED_SHADOW
                        if ((flagsAt(dynamic, a, f) & 0x40000000u) != 0u) {
                            Data tag = attributesAt(dynamic, a);
                            Material pane = mat[tag.id & 8191u];
                            vec3 trans = pane.surf.x == 7. ? vec3(.513, .877, .746)
                                                           : (pane.base.a > .61 ? vec3(.417, .445, .562)
                                                                                : vec3(.769, .838, .887));
                            float inc = abs(dot(d, normalize(cross(edge1, edge2))));
                            float grazing = 1. - clamp(inc, .0, 1.);
                            filterLight *= trans * (1. - grazing * grazing * grazing * grazing * grazing);
                            if (peak(filterLight) < .012)
                                return true;
                            continue;
                        }
#endif
                        return true;
                    }
                    h.t = t;
                    h.i = a;
                    h.dyn = dynamic;
                    h.uv = vec2(u, v);
                }
            }
        }
        if (top <= 0)
            break;
        ix = stack[--top];
    }
    return false;
}
bool blocked(vec3 o, vec3 d, float t) {
    Hit h = Hit(t, -1, false, vec2(0));
    if (moving > 0 && walk(o, d, true, true, h))
        return true;
    return walk(o, d, false, true, h);
}
#ifdef STATIC_PREPASS
layout(r32i, binding = 3) readonly uniform iimage2D hints;
bool knownStatic(vec3 o, vec3 d, inout Hit h) {
    ivec2 tile = (ivec2(gl_GlobalInvocationID.xy) + ivec2(0, originRow)) / TILING;
    int a = imageLoad(hints, tile).x;
    if (a < 0)
        return a == -1;
    Tri f = faceAt(false, a);
    vec3 edge1 = f.b - f.p, edge2 = f.c - f.p;
    vec3 g = cross(d, edge2);
    float det = dot(edge1, g);
    vec3 s = o - f.p;
    if (abs(det) < .00001)
        return false;
    float invDet = 1. / det;
    float u = dot(s, g) * invDet;
    vec3 q = cross(s, edge1);
    float v = dot(d, q) * invDet;
    float t = dot(edge2, q) * invDet;
    // Adjacent faces, very thin triangles and ties must respect the original box tests.
    if (min(min(abs(u), abs(v)), abs(1. - u - v)) < .003 || abs(t - h.t) < .00001)
        return false;
    if (min(u, v) >= 0. && u + v <= 1. && t > .000055 && t < h.t) {
        h.t = t;
        h.i = a;
        h.dyn = false;
        h.uv = vec2(u, v);
    }
    return true;
}
#endif
