# Meridian · interactive light and offline export

[Download the standalone viewer](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Studio.html) · [Build it yourself](../examples/hybrid/README.md) · [Frame records](../benchmarks/results/t4/timing.json)

The fixed workshop can be lit once. The browser then draws the moving mechanism with Fourier motion, four live point-light shadows, directional diffuse probes and a planar floor reflection. Drag the dial to orbit, play the clock or use **G** and **R** to isolate the lighting and reflection. **↓ .forge** exports the current mesh and lens for a full path-traced render.

| Three.js · one pass | Three.js with Forge lighting |
| --- | --- |
| ![WebGL direct](../benchmarks/results/t4/webgl-1.png) | ![Hybrid](../benchmarks/results/t4/webgl-hybrid.png) |
| **Forge · 12 samples** | **Three.js path tracer · 12 samples** |
| ![Native](../benchmarks/results/t4/forge.png) | ![WebGL path tracer](../benchmarks/results/t4/webgl-pt.png) |

These are frame 95 at a common exposure with no final denoiser. The standalone viewer adds anti-aliasing, a glow pass and a responsive camera. On an interactive display there is no need to transfer every full-resolution floating-point frame back to a file.

## Tesla T4 experiment

A single NVIDIA Tesla T4, driver 580.82.07, Linux x86-64, GCC 13.3 Release, OpenGL 4.5 via EGL. Chromium 143.0.7499.4 used ANGLE Vulkan on the **same T4**. A separate availability probe also found a software OpenGL browser path. All measured WebGL processes report NVIDIA Vulkan. The [desktop measurements](comparison.md) were a separate experiment on a GTX 1080.

The [fixture](../benchmarks/README.md) has 109,240 triangles. Each process draws frames 95 through 100 at 512 × 288. The four methods rotate through each position once after a warm-up. The table shows medians across four launches, 20 intervals between writes and four total process times. Raw files are RGB32F PFM. Startup counts the time to load the prepared lighting. The one-time bake is listed separately.

| Method | First write | Between writes | Six frames + exit | Browser update, draw and readback |
| --- | ---: | ---: | ---: | ---: |
| Forge · 12 paths | 319.76 ms | 91.98 ms | 0.81 s | — |
| WebGL · 1 pass | 1,749.19 ms | 242.53 ms | 3.45 s | 19.25 ms |
| WebGL · Forge lighting | 1,391.32 ms | 251.73 ms | 3.07 s | 18.80 ms |
| WebGL · 12 paths | 2,877.27 ms | 889.49 ms | 7.66 s | 631.95 ms |

The browser clock includes camera checks and a synchronous GPU readback. The file clock also includes packing RGB, the loopback upload, Python and disk I/O. It is unsafe to infer display fps by dividing 1,000 by the last column. A 0.45 ms gap between the two raster medians is too small to establish which is faster here.

### When does the work pay back?

[Preparing the cache](../benchmarks/results/t4/bake.json) took **14.827 s** on this run. [2,430 small faces](../benchmarks/results/t4/field.csv) and [six reflection faces](../benchmarks/results/t4/gloss.csv) accounted for 12.973 s of GPU trace timestamps. The total includes launching Forge, file I/O, projection and encoding. The camera test and preparation of the standalone HTML are separate. The serialized cache is 2,126,368 bytes including its header. After expansion the two base textures occupy about 4.03 MiB before reflection filtering and other render targets.

Estimate the cost of a long single process in milliseconds as

```text
first write + (frames − 1) × median interval + one-time bake
```

Against the WebGL path tracer this model crosses at **22 saved frames**. Only six frames were measured per process. A change to the static lighting or architecture requires a new bake. Against native Forge and the one-pass raster there is **no payback in saved-frame time** on this setup. The useful difference is interactive control over a scene with indirect lighting and a live reflection. The hybrid result is an approximation. Its shadows, reflected geometry, specular highlights and indirect response differ from a fresh path trace.

A later [paired atlas test](tuning.md#light-field) produced the identical cache in a median of **1.679 s**. Substituting that cost into the same model moves the estimated crossover against the WebGL path tracer to the second saved frame. That projection combines two measurements from separate runs. The interactive frame cost is unchanged.

## Reproduce or verify

The [measured implementation](https://github.com/DXtR1337/forge-renderer/tree/c490cb6522d41f08df9d0bb99e42c5a5fec3fedb) includes the native renderer and both WebGL paths. The current [orchestrator](../benchmarks/hybrid.py) packages the same rotation. The following command checks the archived data with Python 3.9 or later and no GPU.

```sh
python benchmarks/hybrid.py
```

To collect new results, first follow the [viewer build](../examples/hybrid/README.md) including `npm run build`. Use an installed Chrome or Chromium and `pip install playwright==1.57.0`. Select an ANGLE backend that is hardware accelerated on your machine. Use one fresh output directory per experiment.

```sh
python benchmarks/hybrid.py --run --forge ./forge --chrome "$CHROME_EXE" --angle vulkan --require-gpu NVIDIA --scene meridian.forge --cache tmp-lights/light.bin --output benchmarks/tmp-hybrid
```

The measured VM ran as root in an isolated runtime with trusted local scripts. That case needs `--isolated-root`. For ordinary desktop use run as a standard user with the default browser sandbox.
