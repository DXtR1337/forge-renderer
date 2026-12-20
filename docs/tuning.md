# Which changes paid off?

[Open the offline lab](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Lab.html) · [Run the notebook](https://colab.research.google.com/github/DXtR1337/forge-renderer/blob/v0.1.0/benchmarks/Forge.ipynb) · [Full data](../benchmarks/results/t4/sweeps) · [Protocol](../benchmarks/tuning.md)

On one Tesla T4, grouping 2,430 small light-field images into five atlases cut preparation from **14.782 s to 1.679 s** with the same cache bytes. For the two moving camera shots, submitting all 288 rows together gave a larger gain than refitting the BVH. One refit experiment changed a pixel before denoising. The lab separates such cases from results that matched both images and ray checks.

## Light field

[Four alternating pairs](../benchmarks/results/t4/probes.json) on Linux with driver 580.82.07, after a smaller warm-up. These medians include computing a nine-coefficient representation of directional light at 405 points. The packed cache also contains a reflection map.

| Timed work | Separate faces | Atlas |
| --- | ---: | ---: |
| Trace timestamps for the diffuse field | 12.3346 s | 0.3635 s |
| Whole diffuse field | 13.7504 s | 0.6603 s |
| Field, reflections and packing | 14.7817 s | 1.6785 s |
| Range for the complete job | 14.6533–15.1808 s | 1.6536–1.7015 s |

The atlas resets camera and random coordinates inside each 24 × 24 view. For each run the harness checked all 2,430 diffuse faces, all six 256 × 256 reflection faces and the packed cache. All matched bit for bit within this experiment. **8.81×** is the ratio of the two complete-job medians. A new light field is needed when the fixed scene changes. The [browser experiment](hybrid.md) has its own timings.

## Renderer

The [native counters](telemetry.md) below time each frame through display readback. The extra audit transfer of the HDR buffer and output files are outside this interval. A whole-process measurement includes those costs. CPU and GPU intervals can overlap.

| Experiment | Base | Change | Result | Agreement on these inputs |
| --- | ---: | --- | ---: | --- |
| [Orbit](../benchmarks/results/t4/sweeps/orbit.json) | 530.06 ms | 288 rows together | **416.23 ms** | Exact |
| Orbit | 530.06 ms | 288 rows and refit | 414.73 ms | Changed |
| [Eclipse](../benchmarks/results/t4/sweeps/horizon.json) | 190.18 ms | 288 rows together | **148.82 ms** | Exact |
| Eclipse | 190.18 ms | 288 rows and refit | 148.08 ms | Exact |
| [Meridian shutter](../benchmarks/results/t4/sweeps/paired.json) | 133.96 ms | Full height and refit | **92.29 ms** | Exact |
| [Submission](../benchmarks/results/t4/sweeps/submit.json) | 110.60 ms | One flush per phase | **85.90 ms** | Exact |
| Submission | 110.60 ms | Three mapped upload slots | 129.74 ms | Exact |

The first two shots reuse the [camera study](gallery.md#camera-study) at 512 × 288, 60 samples, five phases and CUDA denoising. Their baseline uses 72-row strips. The smaller Meridian test uses 320 × 180, 25 samples, five phases, 48-row strips and the built-in filter. Submission uses one pinhole pose with 12 samples, five strips and no final filter. The time to save the six comparison frames on the [GTX 1080](comparison.md) answers a different question.

### Why some options stay off by default

- One repeatable change in [Orbit](../benchmarks/results/t4/sweeps/orbit.json) affected one raw pixel on frame 250 and another on 251. At 250 the denoised display differed at 1,439 pixels. The largest channel change was two levels in eight bits. At 251 the display matched. Frames 252 and 253 matched in both buffers. Changed counts in the lab include the warm-up and every repetition.
- In the [separate motion study](../benchmarks/results/t4/sweeps/motion.json), refit lowered median CPU tree construction from 88.72 to 25.25 ms. Median frame time was 133.58 ms before and 133.66 ms after. More efficient CPU work alone did little for this case. Moving the fixed hub changed the winning hit on a small number of pixels.
- In the [12](../benchmarks/results/t4/sweeps/shader.json), [64](../benchmarks/results/t4/sweeps/heavy.json) and [256](../benchmarks/results/t4/sweeps/high.json) sample pinhole sweeps the current parallel-ray path took **81.62, 371.34 and 1,480.09 ms**. The historical control took 82.24, 694.09 and 6,040.21 ms. It reproduced the images but failed the targeted distant-box rejection check. These timings do not establish the cause of earlier desktop stalls.
- The [geometry experiment](https://github.com/DXtR1337/forge-renderer/tree/4440c977832ee9fa4c8176dcf083696412fa10ed) rearranged 80 bytes per triangle from 48 + 32 to 36 + 44. All buffers matched. Its 12-sample, 64-sample and moving medians changed from 82.36 to 85.29, 357.76 to 381.22 and 134.62 to 140.89 ms. The split is available only on that branch.

## Evidence and reproduction

The archived [base build](https://github.com/DXtR1337/forge-renderer/tree/1438ecded0d18a66e47113dfea1fd67718507eab) predates the optional negative recorder. The paired camera tests use that same binary with the later harness. The separate geometry series has its own baseline. The reports carry hashes for the binary, fixture, sources and shaders. A release build can produce different timing and different pixels.

There are 13 experiments, 330 renderer launches and 1,122 observed frames including the one-frame warm-ups. Each variant contributed four measured runs of four frames. The tables above use the median of 12 observations after excluding each launch's first frame. The lab includes all four full process times and the range of observations. Every frame including warm-up participates in output validation. Passing the tested scenes cannot guarantee bitwise equivalence on another scene or driver.

Run these checks without a GPU from the project root. Give each output a new name.

```sh
python -B benchmarks/lab.py --output Forge-Lab.html
python -B benchmarks/probes.py --output benchmarks/results/t4/probes.json
```

To inspect your own unpacked JSON results, use `python -B benchmarks/lab.py --input results --output my-lab.html`. The page labels your GPU and omits the stock atlas experiment. To repeat the atlas study, follow the [bake instructions](../examples/hybrid/README.md).
