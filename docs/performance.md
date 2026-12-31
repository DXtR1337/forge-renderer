# Measuring Forge

Four measurements, from the one that matters most for a film to the one that matters for a kernel:

- [A minute of film](#a-minute-of-film), from the start of the program to a finished file.
- [One frame on a GeForce GTX 1080](#one-frame-on-a-geforce-gtx-1080), film path and path tracer in v0.2.0.
- [Does the comparison still hold](#does-the-comparison-still-hold): Forge next to Blender and Three.js, then and now.
- [Kernels against each other](#kernels-against-each-other), inside the path tracer.

Every table has a file with its raw numbers. Tables with different sizes, samples or cards cannot be compared with each other.

## A minute of film

<!-- minute-table -->
| Scene | How | Size | Frames | Mean frame | Slowest 5% from | Card | Start to finished file | File |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| The Kite | Drawn, `--path ink` | 1920 × 1080 | 1,440 | 56.7 ms | 65.1 ms | 18.1 ms | 83.1 s | 196 MB |
| The Kite | Drawn, `--path ink` | 3840 × 2160 | 1,440 | 112.3 ms | 120.5 ms | 64.7 ms | 163.4 s | 678 MB |
| Meridian | Lit, `--path film`, 9 shutter phases | 1920 × 1080 | 1,440 | 141.4 ms | 143.9 ms | 138.4 ms | 204.7 s | 174 MB |
| The Keeper | Lit, `--path film`, 9 shutter phases | 1920 × 1080 | 1,440 | 317.4 ms | 332.5 ms | 313.8 ms | 464.6 s | 98 MB |
| Meridian | Lit, `--path film`, 9 shutter phases | 3840 × 2160 | 48 | 491.0 ms | 495.8 ms | 483.0 ms | 24.3 s | 15 MB |
| The Keeper | Lit, `--path film`, 9 shutter phases | 3840 × 2160 | 48 | 1059.4 ms | 1108.7 ms | 1051.2 ms | 57.9 s | 12 MB |
| Meridian | Path traced, `--path packed`, 24 samples | 1920 × 1080 | 48 | 1577.8 ms | 1611.0 ms | 1563.0 ms | 76.3 s | 7 MB |

Tesla T4, driver 580.82.07, Intel(R) Xeon(R) CPU @ 2.00GHz, 8 threads. H.264, encoded on the same card.
<!-- /minute-table -->

[Raw data](benchmarks/minute.json), with the time of every frame, the exact arguments and the load on the machine before each row. It names the commit of the measured source.

```sh
python benchmarks/minute.py measure ./build/forge
```

- The clock starts before [`tools/film.py`](../tools/film.py) does and stops when the MP4 is closed. Start, static geometry, shaders, animation, transfer and encoding are inside. The driver had already compiled the shaders once, so a first start takes longer.
- *Mean frame* runs from the pose to the pixels in memory. The first frame is left out of it, but not out of the whole time. *Card* is the part of it that the graphics card worked. A lit frame is posed while the card still works on the one before, so there the card sets the pace. The two drawn rows are from before the next point: there every frame waited for its mesh, and at 1080p posing took 34 of the 57 ms, on one thread of this processor.
- Since then a drawing is posed once for the frames that hold it, and ahead of the card. The table waits for a new run on the T4. On a GeForce GTX 1080 a frame of The Kite went from 59.9 to 44.7 ms at 1080p and from 135.9 to 113.6 ms at 2160p, and one of The Keeper drawn at 1080p from 80.5 to 59.8 ms, with the same bytes in the picture. These are medians of five runs of each build in turns, on a desktop in use, so single runs differ a lot. [Raw data](benchmarks/ink-ahead.json), from `python benchmarks/ink.py since OLD NEW`.
- Rows with 1,440 frames are whole minutes at 24 frames a second. Rows with 48 frames are two seconds of film. They are there for the time of one frame.
- The machine is a virtual one in Google Colab. Each row is one run. It starts when others use at most a tenth of the card and of the processor. When they took more than a tenth of the processor during the run, the script throws the row away and repeats it. The raw data list the share of others in every row and the runs that were thrown away.
- *Lit* takes nine shutter phases with one sample each. *Path traced* takes three phases with eight samples each and the built-in filter. *Drawn* has one moment per frame, and one drawing of the cast lasts two frames.
- The film is H.264 in 8 bits, made by the encoder of the card at a constant quantizer of 16. `--software` uses libx264 on the processor instead.

[Ink](ink.md#what-it-costs) has the cost of the drawn path without a film around it. That table averages only 24 frames, and its frames are up to 15% slower than the rows here. To plan a film, use the rows here.

## One frame on a GeForce GTX 1080

Measured with v0.2.0 on 24 December 2026. The film path and the path tracer have the same shaders today.

<!-- film-table -->
| Scene | How | 1080p | 2160p |
|---|---|---:|---:|
| Keeper | Path tracer, `packed` | 781 ms | 2779 ms |
| Keeper | Film path, `--look classic` | 329 ms | 1035 ms |
| Keeper | Film path | 368 ms | 1195 ms |
| Chronometer | Path tracer, `packed` | 1086 ms | 4005 ms |
| Chronometer | Film path, `--look classic` | 115 ms | 326 ms |
| Chronometer | Film path | 144 ms | 441 ms |

Card and driver: NVIDIA GeForce GTX 1080, driver 582.66. 9 shutter phases, one sample each, median of 12 consecutive frames from the first command to the pixels in memory.
<!-- /film-table -->

`python benchmarks/film_look.py measure ./build/forge` fills this table and the one with [the cost of each control](film-look.md#what-each-one-costs). The raw times go to [film-look.json](../benchmarks/results/film-look.json).

## Does the comparison still hold

[The comparison with Blender and Three.js](comparison.md) was published with v0.1.0, at 512 × 288. On 31 December v0.1.0 and the current code repeated the Forge job of that comparison, in turns, five measured runs each, on the same GTX 1080:

| | v0.1.0 | Now |
|---|---:|---:|
| Median between two saved frames | 113.4 ms | 113.1 ms |
| Linear images of six frames | | the same bytes |

The path tracer has not become slower or faster, and it draws the same picture. The 168 ms in the comparison are from the session published on 20 December, in which all renderers took turns. We do not know what else the card did then. Blender and Three.js were not measured again, so the comparison stays as it was measured, with its own Forge times. [Raw data](benchmarks/packed-since-0.1.0.json)

```sh
python benchmarks/since.py OLD_FORGE ./build/forge meridian.forge
```

`OLD_FORGE` is the program of the [v0.1.0 release](https://github.com/DXtR1337/forge-renderer/releases/tag/v0.1.0), and [meridian.forge](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/meridian.forge) is the scene that all renderers received.

## Kernels against each other

The [benchmark](../tools/benchmark.py) renders the same moving shot through several kernels. It compares raw pixel buffers before timing a separate render. A mode with different pixels gets a failing exit status and no speedup in the JSON report.

### Results with the first packed kernel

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

### Reproduce the two shots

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

### What is timed

- The verification pass saves every requested frame twice, as unnormalized RGBA32F sums and as display RGBA8. The fourth float holds a luminance moment. Both file sizes and SHA-256 digests are checked against `reference` for every pose. The tool batches temporary files to limit disk use.
- Each timed run starts a new process. It renders frame 94 to warm up, then measures frames 95 through 98 at 24 fps. Each pixel gets four samples at each of three shutter positions. The built-in guided filter and full edge checks stay on. The starting mode rotates once per repetition.
- `frame_ms` is host wall time from pose preparation through blocking RGBA readback and the finite-value check. It includes the cost of the tile pass, dynamic mesh preparation, uploads, tracing and post-processing. It excludes program startup, static preparation, optional raw HDR readback, file writing and video encoding.
- `cpu_pose_ms` covers pose generation, validation and the moving BVH build. `gpu_trace_ms` sums GPU timestamp intervals for the shutter phases. `gpu_post_ms` spans post-processing. CPU and GPU intervals may overlap. Adding the columns will double-count work.
- `process_total_s` includes process creation, context and program setup, static BVH construction, warm-up, measured frames and teardown across all repetitions. The verification pass has already exercised the shaders, so this is a warm-cache measure. The driver may take longer on first use.
- The speedup is the reference sum of measured `frame_ms` divided by the tested sum. Each scene and mode has 16 measurements across four distinct frames. The median is the midpoint of the two middle observations. With this small sample the nearest-rank p95 is the largest observation.

### Tuning another scene

The [per-frame JSON counters](telemetry.md) separate moving BVH preparation, uploads, fence waits, dispatch counts and blocking readback.

Keep the same samples, shutter and filter. Try `--modes reference,packed,tiles2,tiles4,tiles8`. A tile that covers many small triangles can require a second traversal. Larger tiles can cost more on geometry with fine detail or a large defocus blur. Append `:2` or `:4` to a mode to test multiple sequential samples per dispatch. For example, `packed:4` runs four paths per invocation when a shutter phase has enough samples left.

For a custom scene use `forge render --stats times.csv`. First render a short range with `--sums` and `--out` to check raw and display outputs on the same driver. Then use `--discard` for the timing pass. To include disk or encoder overhead, time the actual export command separately.

Exact equality on a finite test set is a regression check. It cannot establish universal intersection accuracy or predict timing on another GPU. Compiler decisions, device memory pressure, scene geometry and workload size all matter.
