// Run the actual production traversal on analytically known rays. Each input
// occupies two rows of the stage buffer. No rendering, tone mapping or AA here.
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
    imageStore(accum, pixel, vec4(h.i < 0 ? -1. : h.t, float(shadow), float(before), float(halfOpen)));
}
