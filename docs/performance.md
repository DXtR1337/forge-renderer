# Measuring Forge

The [benchmark](../tools/benchmark.py) renders the same moving shot through several kernels. It compares raw pixel buffers before timing a separate render. A mode with different pixels gets a failing exit status and no speedup in the JSON report.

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

Keep the same samples, shutter and filter. Try `--modes reference,packed,tiles2,tiles4,tiles8`. A tile that covers many small triangles can require a second traversal. Larger tiles can cost more on geometry with fine detail or a large defocus blur. Append `:2` or `:4` to a mode to test multiple sequential samples per dispatch. For example, `packed:4` runs four paths per invocation when a shutter phase has enough samples left.

For a custom scene use `forge render --stats times.csv`. First render a short range with `--sums` and `--out` to check raw and display outputs on the same driver. Then use `--discard` for the timing pass. To include disk or encoder overhead, time the actual export command separately.

Exact equality on a finite test set is a regression check. It cannot establish universal intersection accuracy or predict timing on another GPU. Compiler decisions, device memory pressure, scene geometry and workload size all matter.
