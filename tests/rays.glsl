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

// Supply representative legal reciprocal errors directly to the production
// predicate. No assumption about rounding on the device running this test.
bool closeSlabs() {
    Node box = Node(vec3(.4519999921321869, 0., 0.), 0, vec3(1., .45233601331710815, 1.), 0);
    vec3 inv = vec3(2.2123899459838867, 2.210745334625244, 1.3);
    float shortEnd = uintBitsToFloat(0x3f800001u);
    bool tangent = bound(box, vec3(0.), inv, vec3(0.), 2.) < INF;
    bool clipped = bound(box, vec3(0.), inv, vec3(0.), shortEnd) < INF;
    bool prior = bound(box, vec3(0.), inv, vec3(0.), .9999) == INF;
    box.lo = vec3(INF, -1., -1.);
    box.hi = vec3(INF+2., 1., 1.);
    bool cap = bound(box, vec3(0.), vec3(1.,1.e7,1.e7), vec3(0.), INF) < INF;
    return tangent && clipped && prior && cap;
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
    bool checks = halfOpen && closeSlabs() && flatSlabs(dir.x == 0. ? dir.x : 0.);
    imageStore(accum, pixel, vec4(h.i < 0 ? -1. : h.t, float(shadow), float(before), float(checks)));
}
