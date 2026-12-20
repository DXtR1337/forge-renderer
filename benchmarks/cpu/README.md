# Which part of Forge gets faster with SIMD?

The split search for a triangle BVH is a good place to use a vector register. On one Ryzen core, rebuilding the nine moving trees from a real Meridian exposure took **53.89 ms** in the starting C++ code and **33.25 ms** in the AVX2 prototype. The latter won all 16 paired rounds. A single bottom-up refit barely changed. On a separate Xeon + Tesla T4, the change saved 62 ms on a preview frame and 12 ms on a more expensive frame. GPU tracing can hide CPU work.

## One core, same tree

We ported the benchmark to [Rattle at 3237c1496](https://github.com/anthropics/rattle/tree/3237c1496bb7566637d2bacf51c67d8c984d4e56/rattle). Its [example ray tracer](https://github.com/anthropics/rattle/blob/3237c1496bb7566637d2bacf51c67d8c984d4e56/rattle/examples/ray_tracer/README.md#performance-preliminary) uses a different scene and traversal. Here all four programs consume the same triangle stream, evaluate the same twelve bins and have to produce identical bytes. Each language gets a straightforward version and one optimization pass. These are measurements of these programs on this CPU. The prototype was compiled with `--unproved`. No proof claim is made.

| Sum of moving builds, ms | C++ | Rattle | C++ AVX2 | Rattle SIMD |
| --- | ---: | ---: | ---: | ---: |
| Nine poses, median | 53.890 | 93.410 | 33.249 | 53.378 |
| Nine poses, min to max | 51.017 to 62.103 | 90.382 to 103.096 | 31.050 to 38.273 | 52.107 to 58.000 |
| Six poses, median | 35.020 | 60.607 | 21.927 | 35.514 |
| Six poses, min to max | 33.814 to 35.970 | 59.078 to 64.406 | 20.767 to 23.560 | 34.086 to 37.884 |

Nine-pose capture, same run. Durations below in ms.

| Operation | C++ | Rattle | C++ AVX2 | Rattle SIMD |
| --- | ---: | ---: | ---: | ---: |
| Fixed mesh build | 18.513 | 29.627 | 10.496 | 18.103 |
| Central build plus eight refits | 10.205 | 15.369 | 7.726 | 10.731 |
| One refit | 0.501 | 0.580 | 0.505 | 0.571 |
| Entire process including all three passes | 308.235 | 476.173 | 222.911 | 311.002 |

All programs write nodes, reference records, triangles and attributes for a separate untimed comparison. The four outputs match on each input, including primitive order. Both scenes use 81,216 fixed triangles and 28,024 moving triangles per pose.

| Scene | Output bytes | SHA-256 |
| --- | ---: | --- |
| capture.forge | 82,092,184 | `e46aa0940e06fbe1f3a14c8cf53e79afeae39845a3b0cf36221d16a0c0996d84` |
| meridian.forge | 57,314,576 | `36324b24a57a1a25660acdaa64d9c08bc49ae5ac02783bc69bfc830b33641da8` |

The AVX2 code packs minima and negated maxima into one eight-float register. It preserves the first operand on ties, including signed zeros. An occupancy mask skips cuts that would score the same partition again. Cost arithmetic and the descending tie rule stay scalar. The Rattle experiment also uses SIMD bounds and skips empty cuts. In 16 paired comparisons on nine poses the tuned Rattle build beat the original C++ build five times. Median of the paired speed ratios was 0.982. The corresponding ratio for AVX2 C++ was 1.656. Ratios of the separate medians give different numbers.

As a diagnostic, the split function in these four particular binaries occupied 3,585 / 12,096 / 2,533 / 6,296 bytes respectively. Static disassembly counted 686 / 2,254 / 532 / 1,220 instructions. These counts cannot tell us how many instructions actually retired or why a given run took longer.

### Reproduce

[Raw CPU records](../results/cpu/ryzen.json) include executable and input hashes, tree layouts, order, individual nanoseconds and process times. Host was a Ryzen 7 9800X3D, WSL2 Ubuntu 24.04, GCC 13.3, one allowed logical CPU (10), reduced priority. One initial run of each program warms the input. Each of 16 rounds starts fresh processes in rotating and reversed orders. Within a process the first of three passes warms allocation. Take the median of the two remaining totals, then the median across rounds. The process metric includes startup, input, all passes and output. The build metric excludes them.

From the root of a full Git checkout with Python 3.11 or newer, reproduce the arithmetic on any platform.

```sh
python benchmarks/cpu/check.py
```

For new timings on Linux x86-64 with AVX2, use the test harness on the two trusted demo scenes only. The standalone benchmark programs omit production input checks. [prepare.py](prepare.py) retrieves the original C++ files at `8f308c7` from Git, applies the recorded line edits to generate the optimized sources and verifies both source hashes. Supply your own Rattle compiler and the matching `rattle` source directory for the four-way test. Omit those options and the two Rattle program names for a C++ pair.

```sh
python benchmarks/cpu/prepare.py tmp-bvh --compile --rattle "$RATTLE" --src "$RATTLE_SRC"
python benchmarks/cpu/device.py build/forge tmp-shot
taskset -c 10 python benchmarks/cpu/run.py ./tmp-bvh/native ./tmp-bvh/port ./tmp-bvh/occ ./tmp-bvh/simmask -- tmp-shot/capture.forge meridian.forge > cpu.json
python benchmarks/cpu/check.py cpu.json
```

Use an allowed logical CPU on your host. The second input is the [six-pose comparison scene](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/meridian.forge). The nine-pose scene uses the Meridian orbit camera in [reel.py](../../examples/reel.py). Check input hashes before comparing across systems. Procedural math libraries can produce slightly different mesh bytes. The production library [selects the builder](../../docs/telemetry.md) at runtime. The optional experiments add no Rattle dependency to Forge.

## End to end on a Tesla T4

[Per-process records](../results/t4/builder.json) use the optimized production build at `1bcae8b`, an Intel Xeon CPU @ 2.00 GHz and Tesla T4 with driver 580.82.07. Each case warms both modes once, then alternates six pairs. Metrics below are medians of six observations per mode. All 14 pairs including warmup match in raw RGBA32F sums and PNG bytes. One exposure, nine phases, filter off, requested batch two, fixed frame 25. The 9-sample case has one sample per phase. Tracing and CPU preparation overlap, so the columns cannot be added.

| Frame | Builder | CPU build ms | GPU trace ms | Frame ms | Process ms |
| --- | --- | ---: | ---: | ---: | ---: |
| 192 × 108, 9 spp | scalar | 152.161 | 36.451 | 182.200 | 382.673 |
| 192 × 108, 9 spp | AVX2 | 90.660 | 37.290 | 120.182 | 301.830 |
| 512 × 288, 54 spp | scalar | 159.855 | 289.671 | 333.884 | 535.801 |
| 512 × 288, 54 spp | AVX2 | 95.798 | 289.412 | 321.517 | 484.511 |

Run `python benchmarks/cpu/device.py build/forge tmp-device --render` for a fresh capture and 28 single-frame render processes. The complete process includes startup and teardown. Timing noise at this scale matters, especially once the GPU dominates. Neither case estimates a full film speedup.
