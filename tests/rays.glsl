// Run the actual production traversal on analytically known rays. Each input
// occupies two rows of the stage buffer. No rendering, tone mapping or AA here.
// A flat component may lie on the slab, barely reach it or miss it entirely.
bool flatSlabs(float z) {
    Node box = Node(vec3(0., -1., 1.), 0, vec3(1., 1., 500000.), 0);
    vec3 pad;
    vec3 inv = reciprocalDirection(vec3(z, -z, 1.), pad);
    bool face = bound(box, vec3(1., 1., 0.), inv, pad, INF) < INF;
    bool miss = bound(box, vec3(-.25, 0., 0.), inv, pad, INF) == INF;
    inv = reciprocalDirection(vec3(1.e-31, 0., 1.), pad);
    bool reachable = bound(box, vec3(-4.e-26, 0., 0.), inv, pad, INF) < INF;
    inv = reciprocalDirection(vec3(-1.e-31, 0., 1.), pad);
    box.lo.x = -1.;
    box.hi.x = 0.;
    bool opposite = bound(box, vec3(4.e-26, 0., 0.), inv, pad, INF) < INF;
    return face && miss && reachable && opposite;
}

void main() {
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(pixel, imageSize(accum))))
        return;
    int j = pixel.x;
    vec3 origin = light[j].pos.xyz;
    vec3 dir = light[j].flux.xyz;
    Hit h = Hit(INF, -1, false, vec2(0));
    walk(origin, dir, moving > 0, false, h);
    bool shadow = blocked(origin, dir, 4.);
    bool before = blocked(origin, dir, 1.);
    bool halfOpen = unitRandom(0xffffffffu) < 1. && unitRandom(0u) == 0.;
    bool checks = halfOpen && flatSlabs(dir.x == 0. ? dir.x : 0.);
    imageStore(accum, pixel, vec4(h.i < 0 ? -1. : h.t, float(shadow), float(before), float(checks)));
}
