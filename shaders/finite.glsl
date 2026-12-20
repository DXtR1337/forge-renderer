// Prevent a single non-finite pixel from polluting the entire glare pyramid.
// Count every repair and fail before accepting the frame.
layout(local_size_x = 8, local_size_y = 8) in;
layout(rgba16f, binding = 0) uniform image2D developed;
layout(r32ui, binding = 4) uniform uimage2D faults;
void main() {
    ivec2 at = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(at, imageSize(developed))))
        return;
    vec4 c = imageLoad(developed, at);
    if (any(isnan(c)) || any(isinf(c))) {
        imageAtomicAdd(faults, ivec2(0), 1u);
        imageStore(developed, at, vec4(0., 0., 0., 1.));
    }
}
