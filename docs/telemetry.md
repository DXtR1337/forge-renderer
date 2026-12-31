# Profiling a moving shot

Use an isolated output directory. The ordinary driver-managed path and one-sample dispatches remain the defaults. The opt-in paths below are experiments. The film path is the exception: it turns on `ring` and `refit` by itself.

```sh
./forge render --scene meridian --width 512 --height 288 --spp 25 --shutter 5 --start 95 --frames 6 --discard --stats-json driver.json
./forge render --scene meridian --width 512 --height 288 --spp 25 --shutter 5 --start 95 --frames 6 --discard --upload ring --stats-json ring.json
```

- `--upload ring` keeps four sets of coherent, persistently mapped storage for the moving BVH, triangles, material attributes and camera block. Before reusing a slot, the CPU polls its OpenGL fence and waits only if needed. Growing a buffer retires the old allocation after its fence. A single-phase shot already has a blocking readback per frame, so it has little opportunity to overlap transfers. Four slots can use more memory.
- `--builder auto` checks CPU and operating system support before using the AVX2 split search on x86-64. `--builder scalar` forces the portable path and `--builder avx2` requires support. The JSON report records the selected path. With CMake, `-DFORGE_AVX2=OFF` excludes the SIMD file. Both builders use the same twelve bins, descending tie order and face partition. The SIMD path merges all six bounds together and uses bit masks to skip repeated scores at empty bins.
- `--refit` builds the moving tree from the central pose of every frame. Later phases reuse its face order and update all triangles, attributes and bounds bottom-up. A face count change triggers a rebuild. The method is most useful when consecutive faces still refer to the same part of an object. Rearrangement can enlarge boxes and slow traversal. One-phase renders do no refits.
- `--static-hub` moves eight stationary parts of the built-in Meridian mechanism into the fixed tree. Both partitioning and refitting can affect the winner of a coplanar hit. The ordinary scene export retains the old face order.
- `--batch auto` caps a dispatch at eight samples. The budget of 2,097,152 pixel samples per strip selects a batch, rounded down, with at least one sample. The final group of each shutter phase can be shorter. `--batch N` still selects an explicit count.
- `--flush phase` issues one explicit flush at the end of each shutter phase. The default retains per-strip flushes and, when there is more than one phase, an extra flush at each boundary. Test this separately from batching. A device with a desktop workload may benefit from the smaller submissions.
- `--stats-json run.json` writes a machine-readable record alongside the optional CSV. Both files have the same overwrite protection as rendered frames. Check `complete` and `written` before consuming a run. A caught render exception leaves a partial report with `complete` set to false. An abrupt process exit can leave incomplete JSON.

See the [controlled CPU and device measurements](../benchmarks/cpu/README.md) for a nine-pose example with both builders and the same output bytes.

## Count rays in a diagnostic run

Use `--count-rays --stats-json counts.json`. This compiles an instrumented shader variant. Its atomic operations alter performance. Keep the flag off for timing comparisons. The optional `rays` object records primary samples, continuation and shadow rays, occlusions, moving and static walks, box and triangle tests, surface evaluations, candidate and weighted lamps and maximum observed stack occupancy. Walks may terminate early. Counts exclude the tile candidate prepass. See the [measurements](film-tests.md).

For long frames, the renderer inserts a fence after about 32 Mi primary samples and retires the preceding fence before issuing another. This limits queued work while leaving room for overlap. `queue_checks` and `queue_waits` record polls and waits. `queue_throttle_ms` is host time spent on the queue guard and may overlap GPU tracing. The display readback also verifies that all pixels received an opaque alpha.

## Reading a frame record

The top-level fields cover dimensions, samples, shutter, first frame, requested frame count, traversal mode, tile size, filter, upload and submission settings. Each item in `frames` records the absolute frame index, driver, renderer and the following counters.

| Field | Scope |
| --- | --- |
| `cpu_pose_ms` | Read or generate the poses, validate and build all moving hierarchies. |
| `pose_wait_ms` | Time the frame stood still for a pose that another thread was making. With `--path ink` the work of that thread counts in the `cpu_pose_ms` of the frame that uses it, so the two can overlap with the card. |
| `refits` | Number of moving poses updated without a fresh split. |
| `cpu_build_ms` | Part of `cpu_pose_ms` spent on mesh validation, BVH work and packing records. |
| `upload_ms` | CPU time in the moving mesh and stage transfers, including explicit slot reuse waits. |
| `waits`, `fence_wait_ms` | Number of unsignaled first polls and time waiting for those ring slots. The driver path can still block internally. |
| `gpu_trace_ms`, `gpu_post_ms` | Elapsed GPU timestamp ranges. Other activity can extend them. |
| `readback_ms` | Wall time from requesting RGBA until the fault counter and image have returned. Includes waiting for earlier GPU commands. |
| `frame_ms` | Pose preparation through blocking display readback. This excludes optional extra HDR readback and file writing. |
| `write_ms` | Image encoding and file output in the submission callback. |
| `pose_triangles`, `pose_nodes`, `pose_bytes` | Moving records summed across shutter phases. The byte count includes one stage block per phase. |
| `buffer_bytes` | Requested buffer capacities for the moving geometry and stage at the end of the frame. Excludes fixed assets, driver-internal allocations, textures and any separate central-stage restore in ring mode. |
| `raster_passes`, `map_faces` | Film and hybrid paths. Visibility passes and shadow map faces drawn for this frame. Zero faces means traced shadows. |
| `field_bakes`, `field_paths`, `gpu_field_ms` | Updates of the diffuse light field, their paths and GPU time. |
| `gpu_visibility_ms`, `gpu_material_ms`, `gpu_maps_ms`, `gpu_direct_ms` | Rasterized visibility with screen motion, surface records with occlusion, shadow maps, lamps with contact shadows. |
| `gpu_diffuse_ms`, `gpu_reflection_ms`, `gpu_resolve_ms` | Cached diffuse light, reflections and glass, and adding the phase to the exposure. |
| `gpu_aperture_ms`, `gpu_air_ms`, `gpu_filter_ms`, `gpu_grade_ms`, `gpu_conversion_ms` | Once per frame: streaks and lens, light in the air, denoising with skin, print, video conversion. |
| `center_refit`, `cost_rebuild`, `cost_ratio` | Whether `--motion-window` kept the tree of the last frame, rejected it, and its cost against a fresh one. |
| `rows`, `batch` | Effective strip height and largest sample group for this frame. |
| `dispatches`, `flushes` | Trace kernel launches and explicit `glFlush` calls during tracing. These exclude post-processing and driver-internal work. |

Timing ranges can overlap. Adding the columns will double count work. Compare the same camera and shutter phases and verify raw and display buffers on the same device before drawing conclusions. A faster path on one adapter might be slower on another.

See the OpenGL references for [persistent buffer storage](https://registry.khronos.org/OpenGL-Refpages/gl4/html/glBufferStorage.xhtml) and [client fence waits](https://registry.khronos.org/OpenGL-Refpages/gl4/html/glClientWaitSync.xhtml).
