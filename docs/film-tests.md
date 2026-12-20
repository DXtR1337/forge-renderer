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
