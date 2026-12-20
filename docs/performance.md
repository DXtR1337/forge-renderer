# Measuring Forge

For the [comparison with Blender and Three.js](comparison.md), use the separate 512 × 288 export test. The tests below compare kernels within Forge.

The [benchmark](../tools/benchmark.py) renders the same moving shot through several kernels. It compares raw pixel buffers before timing a separate render. A mode with different pixels gets a failing exit status and no speedup in the JSON report.

## GeForce GTX 1080 results

Measured on Windows x64, NVIDIA driver 582.66, AMD Ryzen 7 9800X3D, MSVC 19.44 Release. The [measured source](https://github.com/DXtR1337/forge-renderer/tree/22772219c51bd76373aac05e4ac2d542c8c277e8) predates the [parallel ray optimization](techniques.md#traversal-choices). Use that revision to reproduce these historical measurements. Each run uses **800 × 450, 12 paths per pixel, 3 shutter phases and the guided filter**. The gallery stills have a separate, higher-quality preset.

| Scene | Mode | Median trace | Median frame | Frame p95 | Sum of frames | Process total | Frame speedup |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | reference | 1607.6 ms | 1627.6 ms | 1974.7 ms | 26.681 s | 34.671 s | 1.00× |
| | packed-local | 1792.3 ms | 1815.2 ms | 2116.2 ms | 28.711 s | 36.903 s | 0.93× |
| | **packed** | 349.6 ms | 371.3 ms | 446.3 ms | 5.857 s | 8.617 s | **4.56×** |
| | tiles4 | 341.2 ms | 364.8 ms | 420.2 ms | 5.565 s | 8.134 s | 4.79× |
| Eclipse | reference | 633.2 ms | 635.6 ms | 775.4 ms | 10.174 s | 14.032 s | 1.00× |
| | packed-local | 620.1 ms | 623.9 ms | 788.6 ms | 10.256 s | 13.793 s | 0.99× |
| | **packed** | 117.0 ms | 120.0 ms | 151.5 ms | 1.941 s | 3.488 s | **5.24×** |
| | tiles4 | 118.4 ms | 121.4 ms | 155.4 ms | 1.973 s | 3.509 s | 5.16× |

All compared frames matched the reference byte for byte in both RGBA32F sums and RGBA8 output on this machine. The reports include the per-frame timings, process times, GPU information, executable digest, shader digests and both image digests per frame.

[Meridian JSON](benchmarks/meridian-gtx1080.json) · [Eclipse JSON](benchmarks/eclipse-gtx1080.json)

The private stack accounts for most of the change here. Holding packed descriptors and uploads fixed, the per-call stack took **4.90×** as long on Meridian and **5.28×** on Eclipse. Packing alone was slightly slower than the reference on these runs. The tile pass helped Meridian and cost a little on Eclipse, so the default uses the private stack with plain packed traversal. Across the four processes, including launch and warm-up, reference took about **4.02×** as long as packed on each scene.

These are comparisons between modes in this build of Forge. They cover two short shots on one GPU. They exclude encoding and optional OIDN. They do not predict the speedup for an entire film, another renderer, a different GPU or another driver.

## Reproduce the two shots

From an extracted release, use a fresh filename for each report. Substitute `.\forge.exe` for `./forge` on Windows.

```sh
python tools/benchmark.py ./forge --scene meridian --width 800 --height 450 --start 95 --frames 4 --warmup 1 --repeats 4 --spp 12 --shutter 3 --modes reference,packed-local,packed,tiles4 --json meridian.json
python tools/benchmark.py ./forge --scene eclipse --width 800 --height 450 --start 95 --frames 4 --warmup 1 --repeats 4 --spp 12 --shutter 3 --modes reference,packed-local,packed,tiles4 --json eclipse.json
```

| Mode | Encoding and traversal |
| --- | --- |
| `reference` | Encode BVH leaf ranges during traversal. Each walk declares a stack. Reuse dynamic buffers when they fit. |
| `packed-local` | Precompute leaf descriptors, refresh dynamic buffer storage and keep the original per-call stack. |
| `packed` | Keep the packed data and reuse a private stack for sequential walks within one invocation. This is the default. |
| `tiles4` | Add the 4 × 4 primary-ray prepass to `packed`. Rebuild it on every shutter phase. |

To isolate the stack change, compare `packed-local` to `packed`. To isolate the tile prepass, compare `packed` to `tiles4`. The variants share the intersection predicate, denoiser, light transport, shutter and output transform. The [traversal notes](techniques.md#traversal-choices) describe the fallback cases.

## What is timed

- The verification pass saves every requested frame twice, as unnormalized RGBA32F sums and as display RGBA8. The fourth float holds a luminance moment. Both file sizes and SHA-256 digests are checked against `reference` for every pose. The tool batches temporary files to limit disk use.
- Each timed run starts a new process. It renders frame 94 to warm up, then measures frames 95 through 98 at 24 fps. Each pixel gets four samples at each of three shutter positions. The built-in guided filter and full edge checks stay on. The starting mode rotates once per repetition.
- `frame_ms` is host wall time from pose preparation through blocking RGBA readback and the finite-value check. It includes the cost of the tile pass, dynamic mesh preparation, uploads, tracing and post-processing. It excludes program startup, static preparation, optional raw HDR readback, file writing and video encoding.
- `cpu_pose_ms` covers pose generation, validation and the moving BVH build. `gpu_trace_ms` sums GPU timestamp intervals for the shutter phases. `gpu_post_ms` spans post-processing. CPU and GPU intervals may overlap. Adding the columns will double-count work.
- `process_total_s` includes process creation, context and program setup, static BVH construction, warm-up, measured frames and teardown across all repetitions. The verification pass has already exercised the shaders, so this is a warm-cache measure. The driver may take longer on first use.
- The speedup is the reference sum of measured `frame_ms` divided by the tested sum. Each scene and mode has 16 measurements across four distinct frames. The median is the midpoint of the two middle observations. With this small sample the nearest-rank p95 is the largest observation.

## Tuning another scene

The [per-frame JSON counters](telemetry.md) separate moving BVH preparation, uploads, fence waits, dispatch counts and blocking readback.

Keep the same samples, shutter and filter. Try `--modes reference,packed,tiles2,tiles4,tiles8`. A tile that covers many small triangles can require a second traversal. Larger tiles can cost more on geometry with fine detail or a large defocus blur. Append `:2` or `:4` to a mode to test multiple sequential samples per dispatch. For example, `packed:4` runs four paths per invocation when a shutter phase has enough samples left.

For a custom scene use `forge render --stats times.csv`. First render a short range with `--sums` and `--out` to check raw and display outputs on the same driver. Then use `--discard` for the timing pass. To include disk or encoder overhead, time the actual export command separately.

Exact equality on a finite test set is a regression check. It cannot establish universal intersection accuracy or predict timing on another GPU. Compiler decisions, device memory pressure, scene geometry and workload size all matter.
