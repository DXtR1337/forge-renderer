# Reproduce the Meridian comparison

One moving mechanism, six frames, one graphics card. [Forge](../README.md), Blender Cycles, EEVEE and three WebGL render paths receive the **same binary scene**. The cameras, triangle coordinates, vertex normals, base colors, roughness, metallic parameters, emitters and four point sources travel together. The lighting equations, sampling, visibility and file paths differ.

[Results and images](../docs/comparison.md) · [Raw observations](results/meridian.json) · [Download the interactive comparison](https://github.com/DXtR1337/forge-renderer/releases/latest/download/Forge-Meridian.html)

To verify the published files or generate a new offline comparison, use only Python 3.9 or newer.

```sh
python benchmarks/verify.py --slabs benchmarks/results/slabs.json
python benchmarks/publish.py compare.html
```

To test the archived comparison in Chromium with Playwright, run `python benchmarks/check_compare.py compare.html --chrome "$CHROME_EXE"` on the file generated above. This checks both rotations at 256 samples and all 26 embedded images.

The final job in the archived campaign was stopped before the first image was saved. For this one case `analyse.py` accepts `--stopped-last "reason"` with `--extra`. Every remaining time and frame stays in the archive. The viewer defaults to the two common 256-sample rotations, with a switch to include the rest.

The [browser lighting experiment](../docs/hybrid.md) adds an optional preview path on a separate machine. It uses a different rotation, with no Blender processes.

[Run paired Forge experiments on a GPU notebook](tuning.md) for phase timings, transfer bytes, shader controls and HDR comparisons.

## What runs

| Path | Integration and output |
| --- | --- |
| Forge | Packed OpenGL traversal. One sample per dispatch. Shallow glossy and diffuse paths with radiance clamps. PFM. |
| Cycles | CUDA on the selected GPU. Two bounces, up to two glossy and one diffuse. Fixed sample count, no final denoiser. Full float EXR. |
| EEVEE | Vulkan, forced adapter, screen tracing enabled. The requested count is a temporal sample count. Full float EXR. |
| Three.js 1× | [WebGLRenderer](https://threejs.org/docs/pages/WebGLRenderer.html) with standard materials, an environment and four 512-pixel point shadow maps. One raster pass. PFM. |
| Three.js AA | The same renderer with a Halton subpixel offset per pass, one shadow update per pose and linear accumulation. PFM. |
| Three.js PT | [three-gpu-pathtracer 0.0.28](https://github.com/gkjohnson/three-gpu-pathtracer/tree/v0.0.28), WebGL 2, three path segments, multiple importance sampling, full resolution, no fallback raster or denoiser. PFM. |

The browser paths use the same camera and indexed meshes, split into one mesh per material. The path tracer assigns a material as it merges each mesh. Reusing the rasterizer’s groups inside two multi-material meshes would change the appearance. The benchmark checks sampled camera projections against the pinhole formula on every frame and rejects a software WebGL device.

## Run locally

The recorded workstation used 64-bit Windows, Python 3.12, an existing Chrome installation, Blender 5.2.1, a GTX 1080 and the release build of Forge. Build Forge or extract it with its shaders. Install the optional comparison dependencies into an isolated environment. The renderer itself does not import these packages.

```sh
python -m pip install numpy opencv-python-headless playwright==1.57.0
cd benchmarks/three
npm ci --ignore-scripts
npm run build
cd ../..
```

Make a new scene file in the repo root. The adapter checks topology, disables aperture, fog and decorative lighting, and maps the scene onto a shared point-light model. It retains all 109,240 triangles. The fixture generated on the measured host has SHA-256 `5f5ab4b6726a1abc232214612d742eb6b619f84313ad39ff936eed056e9725c8`. Math libraries and compilers can change generated vertex bits, so use one file for the entire test.

```sh
./forge export --scene meridian --start 95 --frames 6 --shutter 1 --out source.forge
python benchmarks/native/scene_io.py source.forge benchmarks/native/meridian.forge
python benchmarks/suite.py
python benchmarks/suite.py --extra
```

The last two commands print the order without launching renderers. For a full run, use absolute paths for the three programs. On Windows PowerShell, use `.\forge.exe` and set `$env:BLENDER_EXE` and `$env:CHROME_EXE` to their installed executables. Use the actual graphics card name and the device listed by `blender --background --gpu-backend vulkan --gpu-device help`.

```powershell
$apps = @('--forge', '.\forge.exe', '--blender', $env:BLENDER_EXE, '--chrome', $env:CHROME_EXE, '--angle', 'd3d11', '--cuda-name', 'GTX 1080', '--vulkan-id', '10de/1b80/0')
python benchmarks/suite.py --run @apps
python benchmarks/suite.py --run --extra @apps
python benchmarks/analyse.py benchmarks/tmp-suite benchmarks/tmp-results --extra benchmarks/tmp-extra
python benchmarks/verify.py benchmarks/tmp-results/meridian.json
python benchmarks/publish.py my-comparison.html --report benchmarks/tmp-results/meridian.json
```

Each block uses a fresh directory, a dedicated browser profile and a temporary loopback HTTP server. The server serves only the bundle and the fixture and accepts one RGB image at a time. It stops after each browser process. Allow at least 1.5 GB per block. The second block adds two rotations of the 32 through 256 sample settings. For the first block alone leave out both `--extra` steps and drop `--extra benchmarks/tmp-extra` from the analysis command. The smaller [native-only plan](native/replay.py) covers Forge and Blender.

## Timing

- Render frames 95 through 100 at 512 × 288 pixels and 24 fps with one centered shutter pose. Each job has a fresh process. Warm-up jobs are excluded. Jobs run in sequence.
- A parent clock starts before application launch. The first marker follows the first RGB32F file write. Subsequent intervals are differences between completed writes. Total time also includes shutdown. The browser clock begins before Chrome launch, after the Python driver and loopback server have been initialized. It includes transfer of the local scene, JavaScript and uncompressed pixels.
- The WebGL-only column measures updating the mesh, setting and checking the camera, drawing and reading the float target back to JavaScript. It excludes the RGB repack, transfer and file write. It includes synchronization, so it is not an isolated GPU timer.
- A single-pass raster is a fixed reference across settings. Raster accumulation, temporal samples and path samples have different costs and give different images. These times describe an offline file export on one working desktop.
- The image comparison applies the same fitted curve and sRGB transfer to the linear frames. Error is the mean of per-frame RGB root mean square errors after the curve, before sRGB, using that method’s 256-sample image as its own reference. The 1× raster uses the same rasterizer at 256 subpixel positions. This measures convergence. Different physical models can converge to different images.
