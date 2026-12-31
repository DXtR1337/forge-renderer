# Rendering notes

Forge was developed for short camera moves, often with a large set and a smaller animated subject. Both the Windows and Linux backends dispatch the same OpenGL compute code. This is an offline renderer. It does not need a hardware ray tracing extension.

## Scene to pixels

1. Build the static [hierarchy](../src/bvh.cpp) once. A 12-bin surface area heuristic chooses the splitting axis and position. Keep the two children adjacent, terminate at depth 43 and encode the normal in 30 bits. The two remaining bits indicate alpha tests and tinted shadows.
2. Build the current moving pose on the CPU while the GPU traces the preceding one. The packed paths request fresh backing storage so previous GPU work can keep using its existing buffers. The camera, finite-width light sources and animated geometry change together.
3. For each phase, sample the pixel and a thin lens. The first path uses the centre of both. The shutter schedule starts at the centre, then alternates earlier and later positions. Extra samples go to symmetric time pairs, with any odd one at the centre. The scheduler chooses pairs whose temporal variance best matches the equal-weight phases. For example, 24 samples across 5 phases use 4, 5, 5, 5 and 5 paths. Primary-ray hints, if enabled, are rebuilt for each phase.
4. Trace in [GLSL](../shaders/trace.glsl). Surface response includes visible GGX normals, masked materials and separate shadow transmittance. At each hit a weighted draw selects one direct-light visibility ray. A visible light emitter and a sampled light source are separate artist controls. A glowing mesh alone will not behave like a fully sampled area light.
5. The GPU filter estimates variance from the second luminance moment. It filters demodulated color over increasing pixel distances with depth and normal rejection. Optional [Open Image Denoise](https://www.openimagedenoise.org/documentation.html) receives shutter-integrated guides. The central depth and circle of confusion are retained.
6. A [finite check](../shaders/finite.glsl) runs before the glare mip chain. An invalid developed pixel fails the frame. Every render checks for invalid path samples. Use `--audit` to read back and validate the raw accumulation on the CPU as well. The display pass restores the central exposure, camera and lights, computes glare and applies a film curve.

## The film path

`--path film` replaces steps 3 to 6 above with a different trade.

1. The [rasterizer](../shaders/raster.glsl) writes triangle, barycentrics and depth for each phase through its own point of the lens. No primary rays.
2. [Diffuse light](../shaders/field.glsl) bounces once into a field of 12 × 12 × 8 cells with 128 paths each. It is baked again when lamps or the fixed set change. Horizon occlusion from the depth of the phase darkens it locally.
3. [Lamps](../shaders/mapped.glsl) read depth cubes. Each face draws only the clusters of the tree that can touch it. A scene with glass traces shadow rays instead, because a depth map cannot hold the colour of a pane.
4. [Reflections](../shaders/hybrid_trace.glsl) are traced for the central phase. Later phases take that answer if surface, direction and lamps still agree, and trace again if not.
5. [Streaks](../shaders/smear.glsl) convolve the exposure with the motion over one gap between phases. Energy stays the same. The nearer surface decides, so still things in front stay clean.
6. [The lens](../shaders/layers.glsl) files each phase as far, sharp, near or top, blurs the layers with their own circles and stacks them back to front.
7. [Air](../shaders/air.glsl) adds single scattering along the central ray, with equi-angular samples around each lamp. [Skin](../shaders/skin.glsl) blurs demodulated light with two Gaussians per colour. The [print](../shaders/develop.glsl) comes last.

Phase and sample patterns depend on the pixel and the absolute frame number only. A split render gives the same frames.

## The ink path

`--path ink` shares the geometry, the camera, the lamps and the air with the others, but none of their light transport. The outline comes from blurred coverage, so it is a curve and not a row of samples: two fields meet where their coverage is equal. Each pixel carries four fields at most, whatever the number of materials. Vertices stay exact to 1/16384 of a sample, because a line that stands on a rounded edge trembles in a slow pan. [The six passes and their limits](ink.md)

## Traversal choices

`reference` computes child tokens while walking. `packed` precomputes them on the host. A leaf address occupies 24 bits. If its count will not fit in six bits, an extra record stores the full range. The full traversal stops when its stack is empty.

The packed kernels allocate a single stack of 44 integers per invocation. Although the array appears at file scope, GLSL gives every invocation its own private array. The top index starts at zero on every call. Camera, bounce and visibility rays use it sequentially. This relies on `walk` completing before another walk starts. A nested traversal would need separate storage. Pass `--local-stack` to isolate the effect of this change with the same leaf encoding, sampling and scene data.

`tiles` adds [a primary-ray pass](../shaders/beam.glsl) to the packed path. It bounds an entire pixel tile and the lens footprint. A hint stores a miss or one triangle index. Ambiguous tiles, candidate overflow, long walks, leaf escapes, near ties and boundary cases use the full hierarchy. The moving mesh is tested independently. The cache holds no radiance, normals or shading, and is never carried across poses. A wide aperture or a scene full of small triangles can make this pass slower.

An axis with a direction magnitude below `1e-30` can move by at most `1e-24` over the maximum ray length of one million. [The box test](../shaders/common.glsl) scales that axis by `1e29` and expands the resulting interval by two million on both sides. A point on a true hit is at most 100,000 units from the scaled origin on that axis, so the interval still covers its ray parameter, even for negative directions and signed zero. This also lets the traversal reject boxes far from the ray. Ignoring the entire axis made some paths perpendicular to the floor visit much of the scene.

The main intersection uses a triangle test with an additional dominant-axis projection near shared edges. Setting `--quick-edges` disables the additional test. That changes the precision used by the compiled shader and can produce missed intersections. Treat this option as a different quality setting. The 48-byte record carries all three original vertices, so adjacent faces share identical endpoints even when reconstructing one with addition would round it away. Coincident surfaces can still tie. The renderer makes no guarantee of exact intersections for all floating-point inputs.

## Numerical tests

- The [GPU ray suite](../tests/rays.cpp) uses an analytic triangle at Z = 2 and checks the distance, shadow and a shorter shadow segment. It includes both signs of zero, rays along a bounding face, nearly parallel axes, a shared edge at X = 0.1 in both static and moving meshes, large coincident leaves and the maximum integer-to-float random value.
- The [image suite](../tests/render.py) compares both 32-bit floating-point accumulation and final bytes. It also checks camera restoration, frame resume, texture masks, a moving pose, odd image dimensions, streamed input and a shortened last workgroup.
- The [benchmark tool](../tools/benchmark.py) reports exact agreement only on the tested device and settings. Shader arithmetic, compiler decisions and floating-point contractions can differ between vendors.

## Reading

- Jorge Jimenez and coauthors, *Practical Realtime Strategies for Accurate Indirect Occlusion*, 2016. The occlusion of the film path uses its arc integral.
- Christopher Kulla and Marcos Fajardo, [Importance Sampling Techniques for Path Tracing in Participating Media](https://doi.org/10.1111/j.1467-8659.2012.03148.x). Equi-angular samples for the air.
- Sven Woop, Carsten Benthin and Ingo Wald, [Watertight Ray/Triangle Intersection](https://jcgt.org/published/0002/01/05/). The projection in the edge retest follows the dominant-axis idea.
- Eric Heitz, [Sampling the GGX Distribution of Visible Normals](https://jcgt.org/published/0007/04/01/). See the half-vector sampler in [surface.glsl](../shaders/surface.glsl).
- Tom Duff and coauthors, [Building an Orthonormal Basis, Revisited](https://jcgt.org/published/0006/01/01/). Forge builds a local frame for scattering and light samples.
- Melissa O’Neill, [PCG random number generators](https://www.pcg-random.org/). The shader uses a permuted 32-bit generator and explicitly keeps floating-point draws below one.
- Krzysztof Narkowicz, [ACES Filmic Tone Mapping Curve](https://knarkowicz.wordpress.com/2016/01/06/aces-filmic-tone-mapping-curve/). The display pass uses a fitted curve. It does not perform a full ACES color management transform.
