# How much work survives an edit?

[Watch the cut with sound](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Cut-1080p60.mp4) · [Read the two shots](../examples/film.json) · [Direct an edit](agent.md) · [Raw receipts and frame digests](../benchmarks/results/t4/film.json)

A brass mechanism closes in on a bright sphere. At 2.000 seconds, cut to the dark disk. Change the lamp envelope over the last 12 frames of the mechanism. How much does that cost if both shots are already in the frame cache?

| Work on one Tesla T4 | New frames | Reused | Primary samples | Time inside Forge |
| --- | ---: | ---: | ---: | ---: |
| First version, light ends at 3.0 | 240 | 0 | 19,906,560,000 | 511.045 s |
| Final version, light ends at 0.12 | 12 | 228 | 995,328,000 | 37.336 s |
| Plan again after both | 0 | 240 | 0 | CPU only |

One pair of runs, 1920 × 1080 at 60 fps, 40 samples per pixel split between five shutter phases, OIDN 2.5.1 CUDA, driver 580.82.07, Linux, FFmpeg 6.1.1 and [build 82a0509](https://github.com/DXtR1337/forge-renderer/commit/82a0509ee26439f4813a5e01227e611cb6424af1). A preview of the same scenes had run first. The 13.69× ratio describes this particular edit with a warm cache. It depends on what changed and on which scene needs work. It does not measure a change in ray tracing speed.

The clock includes planning, cache reads and checks, creating the renderer, drawing and denoising missing frames, video encoding and muxing the complete MP4. Excluded are process startup, cloud transfer, music, the corner mark and the delivery transcode. The two measured streams were silent, independently coded H.264 frames, 81,578,776 and 81,199,075 bytes. We checked the keyframe flags and 60 Hz presentation times with ffprobe. All 240 frames in each stream had distinct decoded hashes. Only frames **108 through 119** differed between the two streams. The linked film includes the final sound mix and DXtR mark. Its file hash differs from the measured intermediate.

## Repeat the edit

Use a fresh directory, a single build, the same driver, encoder and filter for both runs. Copy [film.json](../examples/film.json) there. Adjust `FORGE` and `OIDN_LIB` to absolute paths or omit both `--cuda` pairs to test the built-in denoiser. The sample limits below apply to this film.

```sh
python3 -c 'import json; d=json.load(open("film.json")); d["shots"][0]["light"]["to"]=3; print(json.dumps(d))' > earlier.json
"$FORGE" film earlier.json --cuda "$OIDN_LIB" --out earlier.mp4 --max-samples 19906560000
"$FORGE" plan film.json --cuda "$OIDN_LIB"
"$FORGE" film film.json --cuda "$OIDN_LIB" --out plate.mp4 --max-samples 995328000
"$FORGE" plan film.json --cuda "$OIDN_LIB" --max-samples 0
ffmpeg -v error -i earlier.mp4 -f framemd5 earlier.txt
ffmpeg -v error -i plate.mp4 -f framemd5 plate.txt
diff earlier.txt plate.txt
```

Run `python3 -B benchmarks/film.py` in the checkout to verify the archived measurements without a GPU. It recomputes changed intervals, sample counts, the draft reorder, counter checks and timing summaries from the checked-in records.

## A quick motion decision

For the two-shot example, a numbered preview chose `[0,53,107,113,119]` and `[0,30,60,89,119]`. Changing only the tail used 8 images again and rendered 2. This was the reverse edit, dark to bright. The first call took 25.752 s including cold setup, the second 0.287 s. No speed ratio can be isolated from those times.

An earlier [draft test](../benchmarks/results/t4/cut.json) used `forge film --example` on 46bc5b3. The 120-frame draft at 512 × 288 and 6 spp took 7.521 s to cache. Switching the final light from 0.2 to 3 took 0.910 s for 12 frames. With the same cache, joining both versions in reverse edition order took 0.238 s for 240 frames. Each decoded frame matched its intended source. The draft used the built-in filter. These are individual timings.

## Where the rest of the time went

The [earlier showreel](../benchmarks/results/t4/reel.csv) spent 1650.878 s of 1836.072 summed frame seconds inside the GPU trace timestamp range and 164.334 s in GPU post-processing. These measurements overlap host work. Separate output callbacks totalled 3.565 s. That workload is dominated by tracing. Shorter shots or different sample counts can behave differently.

A [counter check](../benchmarks/results/t4/rays.json) used 512 × 288 at 27 spp, automatic batching, phase flush and `--audit --sums`. On fde066c, each view was run eight times with counters off, on, on, off, repeated twice. Raw accumulators and display output matched within each view.

| View | Primary + continuation + shadow | Box tests | Triangle tests | Peak stack |
| --- | ---: | ---: | ---: | ---: |
| Meridian 95, 3 phases | 15,331,894 | 1,142,255,327 | 135,296,385 | 15 |
| Eclipse 95, 3 phases | 9,846,000 | 848,165,550 | 61,742,253 | 13 |
| Stage, orbit 217°, distance 0.94, 9 phases | 12,341,529 | 848,305,711 | 115,584,895 | 14 |

The [high-sample reverse view](../benchmarks/results/t4/reverse.json) also exercises queue throttling at 1920 × 1080 and 432 spp. Before throttling, long submissions on this device sometimes returned an all-zero image. The underlying driver cause is unknown. An incomplete display write now fails instead of entering the cache. See [profiling](telemetry.md).

## Two rejected shortcuts

[Experiment](../benchmarks/visibility.py) · [All timings and hashes](../benchmarks/results/t4/visibility.json). The script ran against the db37cc2 shader tree. On the same T4, one warm-up and eight measured rounds per path per view, all 108 HDR and PNG pairs matched their own scene reference. Median GPU trace milliseconds follow.

| 512 × 288 | Packed | + saved lower bound | Tiles | + packed mask |
| --- | ---: | ---: | ---: | ---: |
| Meridian, 48 spp | 258.341 | 340.528 | 269.823 | 269.074 |
| Eclipse, 48 spp | 99.831 | 133.718 | 99.701 | 99.972 |
| Nine poses, 54 spp | 282.243 | 371.668 | 301.859 | 300.061 |

Storing a lower distance bound alongside each deferred node slowed traversal. A packed mask for coherent hits changed the tiled result by less than 1% in these trials. Neither experiment changed the production shaders.

## Check the animation handoff

The [GLB](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Motion.glb) carries nine instants of one exposure. On the 8d8d22d Linux build the largest screen-space error across 234,216 moving vertex positions was 0.000037 px at 960 × 540. The [check](../benchmarks/motion.py) also compares normals, indices, pose times, light positions and camera axes. The [Khronos validator](https://github.com/KhronosGroup/glTF-Validator) 2.0.0-dev.3.10 reported zero errors and zero warnings for Meridian and an eight-frame Eclipse export. It flags unused UV sets as informational. This checks geometry and animation, with no promise of identical shading in another application.

```sh
./forge export --input Meridian-Stage.png --out recorded.forge
./forge export --input Meridian-Stage.png --out motion.glb
python3 -B benchmarks/motion.py recorded.forge motion.glb
```

## Cost of directing a shot

### One call for ten edits

One warm Windows process per protocol applied the same ten edits in each order of an alternating 20-pair test. The changes include moving the camera, a reverse replay and a cut. Both paths finish on the same 252-frame project with matching JSON digests. Measurements include local serialization, pipes, validation and planning. The GPU budget was zero. Build `9961679`, Ryzen 7 9800X3D, Python 3.12, tiktoken 0.12.0 with `o200k_base`.

| Protocol | Requests | Input + output tokens | Median summed round trip |
| --- | ---: | ---: | ---: |
| JSON lines | 10 | 142 + 628 | 6.870 ms |
| JSON lines | 1 | 143 + 66 | 0.772 ms |
| MCP | 10 | 422 + 974 | 8.373 ms |
| MCP | 1 | 171 + 101 | 0.930 ms |

Token counts cover individual compact wire messages, excluding newlines, initialization, loading the project, inspection and rollback. The tool schema was 441 tokens once. Model wrappers, inference, images and network requests are outside these numbers. [Commands, replies and timings](../benchmarks/results/agent/session.json)

### Six variants at one instant

On Tesla T4, driver 580.82.07, a fresh agent prepared [six choices](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Choices.png) for one shot, repeated the request, picked the second option and undid that edit. One initial pair warmed the driver, followed by eight pairs in alternating order at different frame numbers. Build `fc06454` opened one context per variant. Build `d3241e5` shared the context, fixed mesh and denoiser for each source. All nine pairs had identical PNG hashes. The sheet used 1,036,800 primary samples. A warm cache repeat used zero.

| Median after warm-up | Separate contexts | Shared context |
| --- | ---: | ---: |
| First six-view sheet | 649.0 ms | 352.5 ms |
| Same sheet from cache | 5.0 ms | 5.0 ms |
| Entire process including inspection and undo | 689.879 ms | 394.050 ms |

The one-time shader compilation can cost seconds on a fresh machine. The same setup also keeps a scene loaded for consecutive shots of a film. This comparison measures a sheet, so it cannot predict the savings on a new long render. [Ordered pairs](../benchmarks/results/agent/takes.json)

### CPU checks before a render

On Windows, 12 paired measurements with alternating build order showed a 240-frame plan going from 3.607 to 0.827 ms. Planning 120 frames with the released Stage PNG went from 174.35 to 62.95 ms. Exporting the stored scene in a fresh process went from 227.19 to 165.06 ms, including 15,604,848 bytes of output to a pipe. `428f29a` and `329c1ea` returned the same plans and extracted sequence. [Paired records](../benchmarks/results/agent/startup.json)

The camera test used three different aspect ratios with 19 poses each. The largest pinhole reprojection residual reported by `scout` on `dcdd6a3` was 0.0006 px at 3840 × 2160. It measures the selected point before depth of field and motion blur. Several poses deliberately pass behind foreground objects. [Shots and warnings](../benchmarks/results/agent/framing.json)

A 64 × 64 query on [Meridian.fneg](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian.fneg) read 934,032 logical bytes for the full exposure and 147,600 for the central phase. Median round trips took 4.223 and 0.895 ms, each with a 48-token response. All 40 comparisons with an independent full read agreed to within 0.000002 stops using the six-significant-digit returned gains. Saving a reusable recipe also reads the entire file once to identify it.

### Hold other areas steady

The [light test](../benchmarks/results/agent/lighting.json) measures the dial and three other regions **after** applying the saved recipes to the original floating-point data. All numbers are changes in stops.

| Operation | Dial | Mount | Pivot | Glow |
| --- | ---: | ---: | ---: | ---: |
| Target +0.4 | +0.4000 | +0.3195 | +0.2105 | +0.0056 |
| Same target, protect three areas within ±0.05 | +0.4000 | +0.0500 | +0.0455 | +0.0055 |

Adding the dark part of the room as a fourth constraint restricts the predicted dial range to −0.250 through +0.2195 stops. The agent returned that range and saved no recipe. [Apply this grade](agent.md#solve-a-light-change)

### Reproduce

Run from the root of the source tree. The verification commands read stored observations. Live CPU tests require the executable and release files. Use Python with NumPy and install tiktoken to measure tokens. For historical pairs, supply builds of the commits above in order.

```sh
python benchmarks/agent.py --verify benchmarks/results/agent/session.json --tokens
python benchmarks/agent.py --exe ./forge --negative Meridian.fneg --output session.json
python benchmarks/lighting.py --exe ./forge --negative Meridian.fneg --output light.json --save grade.json
python benchmarks/takes.py --verify benchmarks/results/agent/takes.json
python benchmarks/takes.py --measure ./before/forge ./after/forge --output takes.json
python benchmarks/startup.py --verify benchmarks/results/agent/startup.json
python benchmarks/startup.py --measure ./older/forge ./newer/forge --stage Meridian-Stage.png --output startup.json
```
