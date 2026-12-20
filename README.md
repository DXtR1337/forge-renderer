# Forge · C++ / OpenGL

**An offline 3D film renderer for artists and AI agents, written in C++17 and GLSL.** Direct a shot in JSON, compare cameras in one image and cut a movie without tracing unchanged frames again. Forge uses OpenGL 4.5 compute shaders. It grew out of the tools used to make *Borrowed Time*.

[![Build and verify](https://github.com/DXtR1337/forge-renderer/actions/workflows/ci.yml/badge.svg)](https://github.com/DXtR1337/forge-renderer/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/license-MIT-43766b)](LICENSE)

![Meridian, a brass orrery rendered on a dark optical bench](docs/images/meridian.jpg)

*Meridian* &nbsp; / &nbsp; brass, enamel and a caged incandescent pearl. The [instrument and its animation](src/scene.cpp) are built entirely from code.

[Watch the film with sound](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Showreel-Music-1080p60.mp4) · [Agent guide](docs/agent.md) · [Download a release](https://github.com/DXtR1337/forge-renderer/releases/latest) · [Blender and Three.js](docs/comparison.md) · [Kernel timings](docs/performance.md) · [Scene format](docs/scene-stream.md) · [Polski](docs/pl.md)

[Open the GPU notebook](https://colab.research.google.com/github/DXtR1337/forge-renderer/blob/v0.1.0/benchmarks/Forge.ipynb) · [How to reproduce a measurement](benchmarks/tuning.md) · [Frame timings and counters](docs/telemetry.md)

## Direct a film

Extract a [Windows x64](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/forge-0.1.0-windows-x64.zip) or [Linux x86-64](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/forge-0.1.0-linux-x86_64.tar.gz) build. Start with [two shots](examples/film.json) that cut on the last glint of a brass ring. The first command estimates work on the CPU. The second makes a small contact sheet. The third needs FFmpeg with libx264 on PATH.

```sh
./forge plan examples/film.json
./forge preview examples/film.json
./forge film examples/film.json --draft
```

Connect an agent with `forge mcp --root .` or pipe JSON lines to `forge agent --root .`. Both accept the same editing requests. Ask the single tool `forge_film` to change the last 12 frames of a shot.

```jsonl
{"project":{"id":"dial","seconds":2,"orbit":[-38,1],"track":"core"}}
{"action":"compare","edit":{"id":"dial","light":{"to":0.12,"last":12}}}
{"action":"save"}
```

[Six camera choices](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Choices.png) · [Before and after](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Compare.png) · [Watch the cut](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Cut-1080p60.mp4) · [Verify the measurements](docs/film-tests.md)

On one Tesla T4, the [two-shot edit](docs/film-tests.md) reused 228 of 240 frames and delivered the revised 1080p60 movie in 37.34 seconds. The first version took 511.05 seconds. A new camera move throughout the film can still require every frame.

### Relight a frame

Download [Darkroom](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Darkroom.html) and open it offline. Try a double flash or change the light on the brass. The [editable PNG](docs/lightprint.md) can also carry the original geometry, camera and motion. The [meter](docs/agent.md#solve-a-light-change) measures selected areas on the CPU and saves a grade for the same editor.

## Your first frame

Forge runs on **Windows x64** with WGL or **Linux** with headless EGL. Both paths use OpenGL 4.5 core compute shaders. A dedicated GPU is recommended. Mesa software rendering also works for small tests.

Extract the release and open a terminal. The executable contains its shaders and both procedural scenes. On Windows PowerShell, use `.\forge.exe` in place of `./forge`.

```sh
./forge info
./forge render --scene meridian --out first.png
./forge render --scene eclipse --width 1280 --height 720 --spp 32 --out eclipse.png
```

The first command prints the device and driver limits. Allow time for the driver to compile the shaders on first use. The first render defaults to 960 × 540 and 16 samples per pixel. Existing files are protected unless you pass `--force`.

![Eclipse, an accretion disk above a basalt causeway](docs/images/eclipse.jpg)

*Eclipse* &nbsp; / &nbsp; a moving beacon, a basalt causeway and a luminous disk. The [lensing shader](shaders/effects.glsl) integrates a bent ray through a rotating disk. See [gallery settings](docs/gallery.md) to reproduce both frames.

## Explore the shot

[Open the offline viewer](https://github.com/DXtR1337/forge-renderer/releases/latest/download/Forge-Studio.html) · [T4 measurements](docs/hybrid.md) · [Build the example](examples/hybrid/README.md)

The experimental Meridian viewer bakes the fixed studio in Forge, runs the moving parts with Three.js, and exports an orbit and pose back into the C++ renderer. The [camera study](examples/reel.py) shows how to replace a procedural camera on each shutter phase while streaming into FFmpeg.

## Render a model

```sh
./forge render --obj examples/beacon.obj --out beacon.png
./forge render --obj model.obj --up z --spp 60 --shutter 5 --out frame.png --pfm light.pfm
```

The studio scales a Wavefront OBJ to the turntable, lights it and animates a camera orbit. Y is up by default. Positions, UVs, normals, negative indices and convex polygons are supported. Triangulate concave faces first. The importer recognizes `usemtl` names `gold`, `ceramic`, `onyx`, `silver`, `glass`, `light` and `copper`. Other names use brushed blue-grey metal. The loader reads only the OBJ. For textured materials, use the [binary scene interface](docs/scene-stream.md).

## Animate

```sh
./forge render --frames 24 --fps 24 --spp 15 --shutter 3 --out take.png
python tools/film.py ./forge take.mp4 --frames 192 --fps 24 --spp 24 --shutter 3
```

The first command writes numbered PNGs. The second sends RGBA frames directly to FFmpeg and renders one eight-second cycle of Meridian. Use `--obj examples/beacon.obj` for a studio orbit or `--input shot.forge` for a [custom animation](docs/scene-stream.md). Use `--nvenc` with a compatible NVIDIA encoder. This movie helper uses Python 3.9 or newer and FFmpeg on PATH. The optional negative and print tools also use NumPy.

Each shutter phase gets its own camera, geometry, lights and acceleration structure. Use an odd phase count from 1 to 9 and choose an spp count divisible by it. `--start 95` resumes a procedural animation at frame 95 with the same absolute time and film grain. No previous frames are needed.

## Build from source

Use a C++17 compiler and CMake 3.20 or newer. A system OpenGL driver supplies the API. On Ubuntu, install `build-essential cmake libssl-dev libegl1 libegl-mesa0 libgl1-mesa-dri` for the Mesa path. On Windows, install the Visual Studio C++ desktop tools with the Windows SDK.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix package
```

Run `./package/forge check` to compile the shader variants on the current driver. To include GPU and end-to-end tests in CTest, add `-DFORGE_GPU_TESTS=ON` at configure time. For a small Linux CI test, use `LIBGL_ALWAYS_SOFTWARE=1` with Mesa.

## Performance

On a GeForce GTX 1080 at 512 × 288, the median time between **saved** Meridian frames at 12 samples was **168 ms for Forge**, **416 ms for Blender Cycles** and **877 ms for the Three.js path tracer**. EEVEE took 122 ms. A single WebGL raster pass took 46 ms including transfer and saving. The same geometry produces visibly different light transport. [Compare the images, outliers and all sample counts](docs/comparison.md) or [reproduce the run](benchmarks/README.md).

On a **GeForce GTX 1080**, the [first revision](https://github.com/DXtR1337/forge-renderer/tree/22772219c51bd76373aac05e4ac2d542c8c277e8) of the packed kernel rendered the measured frames **4.56× faster on Meridian** and **5.24× faster on Eclipse** than Forge’s reference path. Both raw floating-point sums and display pixels matched. These are short 800 × 450 runs at 12 samples per pixel on one driver. Across whole processes with warm-up, the ratio was 4.02× for each scene.

[Run the benchmark](docs/performance.md) · [Meridian data](docs/benchmarks/meridian-gtx1080.json) · [Eclipse data](docs/benchmarks/eclipse-gtx1080.json)

## Inside a frame

- [Acceleration](src/bvh.cpp) builds separate 12-bin SAH hierarchies for the fixed set and each moving pose. Two 32-byte child records sit together. Packed leaf addresses keep an escape path for coincident faces.
- [Light transport](shaders/trace.glsl) traces a jittered thin-lens camera, direct lighting, glossy and diffuse bounces, alpha cutouts and tinted shadows. Rough reflections use visible GGX normals. Paths are deliberately shallow, with fill lighting and a radiance clamp for stable film work.
- [Reconstruction](shaders/reconstruct.glsl) uses normal, depth and albedo guides. `--filter off` bypasses this filter. With an existing Open Image Denoise 2 installation, set `--filter oidn` or `--filter cuda` and pass `--oidn-lib` with the full path to its library. No OIDN files are distributed.
- [Development](shaders/develop.glsl) applies bloom, a display curve and grain. `--pfm` gives you linear RGB before the denoiser and the film curve. `--sums` exposes the full accumulation buffer for comparison.
- [C++ scene API](src/scene.hpp) and [Python example](examples/scene.py) provide two ways to build a custom shot. The executable embeds the default shaders. Developers can supply an explicit `--shaders` override.

## What ships

The release includes the command-line renderer, readable GLSL, source, examples and tests. Both demo scenes are original procedural models. There are no game assets, recordings, cloud services or third-party runtimes in the archives. Forge is an offline renderer. The display curve and lighting are designed for art direction. See [the rendering notes](docs/techniques.md) for limits and references.

## Contributing

Start with [the checks and comparison protocol](CONTRIBUTING.md). Please include the scene, driver, command and numerical differences with any performance claim. The [CPU inspector](tools/inspect_scene.py) can check a scene stream without a graphics driver.

Created by **Michał Wiencek** · [DXtR1337](https://github.com/DXtR1337) · [MIT](LICENSE)
