# One camera, six rendering paths

[Interactive comparison for download](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Meridian.html) · [Raw data](../benchmarks/results/meridian.json) · [Reproduction steps](../benchmarks/README.md)

These numbers were published with v0.1.0 on 20 December 2026. On 31 December the current code wrote the same images for this job, and v0.1.0 and the current code were equally fast. [What was checked](performance.md#does-the-comparison-still-hold)

How long does a moving shot take to **save to disk**? Here is frame 95 from a six-frame export. Each renderer receives the same 109,240 triangles, pinhole camera, material parameters and four point lights. Compare the reflections on the inner rings and the shadow under the stand. All views use the same exposure and display transform.

| Forge · 12 | Cycles CUDA · 12 | Three.js path tracer · 12 |
| --- | --- | --- |
| ![Forge](../benchmarks/results/views/forge-12.png) | ![Cycles](../benchmarks/results/views/cycles-12.png) | ![Three.js path tracer](../benchmarks/results/views/webgl-pt-12.png) |
| **EEVEE · 12** | **Three.js raster · 12** | **Three.js raster · 1** |
| ![EEVEE](../benchmarks/results/views/eevee-12.png) | ![Three.js AA](../benchmarks/results/views/webgl-aa-12.png) | ![Three.js single pass](../benchmarks/results/views/webgl-1-1.png) |

## What a short export costs

Windows 11, Ryzen 7 9800X3D, GeForce GTX 1080, driver 582.66. Blender 5.2.1 used CUDA for Cycles and Vulkan for EEVEE. Chrome 159.0.8154.112 used ANGLE with Direct3D 11, Three.js r187 and [three-gpu-pathtracer 0.0.28](https://github.com/gkjohnson/three-gpu-pathtracer/tree/v0.0.28). The test ran frames 95–100 at **512 × 288, 12 samples, one shutter phase** with no final denoiser. The single-pass reference always draws once.

| Renderer | First saved frame | Next saved frame | Six frames and exit |
| --- | ---: | ---: | ---: |
| Forge | 355.77 ms | 167.75 ms | 1.24 s |
| Cycles | 2,589.80 ms | 416.44 ms | 4.85 s |
| Three.js path tracer | 11,214.59 ms | 877.49 ms | 15.83 s |
| EEVEE | 2,881.27 ms | 122.05 ms | 3.74 s |
| Three.js AA | 593.53 ms | 55.96 ms | 1.14 s |
| Three.js single pass | 522.54 ms | 46.25 ms | 0.93 s |

Each column has its own median. For launch and exit times there are three fresh processes per method after a warm-up. For the middle column there are 15 intervals between completed RGB32F file writes. The browser has to read pixels back to JavaScript and send them over loopback. Inside the browser the update, draw and readback alone took 6.0 ms for a single pass, 8.4 ms for AA and 835.8 ms for the path tracer. These are elapsed times. A live canvas can avoid the entire export step.

In this shot, at 12 samples, Cycles took **2.48×** the time between Forge saves and the Three.js path tracer took **5.23×**. Both raster paths and EEVEE saved subsequent frames faster than Forge. The three path tracers make different choices about indirect light, environment lighting, sampling and energy clamps. Equal sample counts do not guarantee equal quality. A 512 × 288 measurement on one card cannot predict a 4K film.

## How the sample count changes the result

Median milliseconds between saves. Each row uses rotations completed by all five methods. After the warm-ups, 67 of 70 corresponding frame intervals were shorter in Forge than in Cycles.

| Requested samples | Forge | Cycles | Three.js PT | EEVEE | Three.js AA | Intervals per method |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 12 | 167.75 | 416.44 | 877.49 | 122.05 | 55.96 | 15 |
| 32 | 380.60 | 721.44 | 2,161.19 | 200.21 | 52.41 | 15 |
| 64 | 700.14 | 1,325.67 | 4,231.91 | 312.75 | 66.14 | 15 |
| 128 | 1,515.29 | 2,520.09 | 8,352.27 | 538.48 | 81.55 | 15 |
| 256 | 2,970.18 | 6,639.25 | 16,835.86 | 1,077.52 | 132.42 | 10 |

- At 64 samples, three long Forge intervals of 9.53, 6.44 and 2.90 seconds remain in the data. The Cycles to Forge ratio drops from 1.89× for the median interval to 1.10× for the sums of full process times. This run cannot isolate the cause.
- At 256 samples, the last Cycles job was stopped before saving its first frame. The row above uses the two common rotations. The [archive](../benchmarks/results/meridian.json) also retains the third run for each of the other methods. Including it puts Forge at 2,811.53 ms. The offline comparison lets you switch between these two views.
- Raster AA uses a jittered accumulation, EEVEE uses temporal samples, and the path tracers sample light paths. The slider shows the saved images at each setting. The error column measures convergence toward each method’s own 256-sample output.

## A change that mattered at 256 samples

In an earlier pass on the same input, nearly parallel rays could visit unnecessary nodes in the acceleration structure. The [revised slab test](https://github.com/DXtR1337/forge-renderer/commit/6a2b3215a683359cf9f9eb0073c86bdedf82b456) keeps rays on box boundaries while pruning distant boxes. In a separate six-frame run, the median of five intervals at 256 samples dropped from **7,240.01 to 2,877.46 ms**. The saved PFM hashes matched for all 60 measured images and one warm-up across the [before and after runs](../benchmarks/results/slabs.json). This is a separate observation on a small scene. Lower sample counts did not show a consistent gain across runs.

Pooling the full pass with a three-frame check gives seven intervals at 256 samples. The corresponding medians are 7,389.98 ms and 2,810.25 ms (2.63×). The four low-sample runs went the other way. At 12 samples the medians were 148.55 ms before and 162.34 ms after over 20 intervals each. These separate runs do not isolate the cost of individual instructions.

## Audit trail

The [harness used for this run](https://github.com/DXtR1337/forge-renderer/tree/91e7c2d6b45c3e87d682432d59dc8e2e8b6531cd/benchmarks) and [Forge shaders](https://github.com/DXtR1337/forge-renderer/tree/6a2b3215a683359cf9f9eb0073c86bdedf82b456/shaders) are versioned. The first collection recorded the source `render.js` and omitted the same-named browser bundle digest. The repeat collection records them separately. The [verifier](../benchmarks/verify.py) reconstructs the schedule, 83 completed processes, 468 frame records, timing tables and 26 PNG checksums. The raw PFM and EXR images are represented by their digests. Reproducing the image error measurements requires a new export.
