# Forge · C++ / OpenGL

**An offline film renderer written in C++17 and GLSL.** It runs on OpenGL 4.5 compute shaders, without an engine or ray tracing hardware. It grew out of the tools used to make *Borrowed Time*.

[![Build and verify](https://github.com/DXtR1337/forge-renderer/actions/workflows/ci.yml/badge.svg)](https://github.com/DXtR1337/forge-renderer/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/license-MIT-43766b)](LICENSE)

![An old lighthouse keeper in a yellow oilskin, lit by a brass lantern in the rain](docs/images/keeper.jpg)

*The Keeper* &nbsp; / &nbsp; one frame, straight from the program, on a GeForce GTX 1080. **[Watch it in motion, in 4K](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/Forge-Keeper-2160p24.mp4)**. The face, the beard, the coat, the lantern and the rain are [one C++ file](src/keeper.cpp). There are no models or textures to download.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
./build/forge render --scene keeper --path film --shutter 9 --width 1920 --height 1080 --out keeper.png
```

You need a C++17 compiler, CMake 3.20 and an OpenGL 4.5 driver, on Windows or Linux. With Visual Studio the program is in `build/Release`. Further down it is just `./forge`. [Packages, ready builds and tests](#build-from-source)

## What changed in v0.2.0

The film path is new. It rasterizes what the camera sees, caches slow light and then finishes the frame like a camera and a print would. Left: the same path with [`--look classic`](docs/film-look.md). Right: as it comes.

![The whole frame, plain on the left and finished on the right](docs/images/keeper-look.jpg)

**Fast things leave streaks.** Nine shutter phases used to leave nine copies of every drop.

![Rain as rows of dashes, then as streaks](docs/images/keeper-streaks.jpg)

**Lamps out of focus are discs.** Before, each one broke into the few lens positions it was seen from.

![Harbour lamps as clusters of dots, then as round discs](docs/images/keeper-lens.jpg)

**Skin lets light in.** Three millimetres of it, in red.

![The face with a hard surface, then with light below the skin](docs/images/keeper-skin.jpg)

**The air catches the lamp.**

![The lantern in clean air, then in haze](docs/images/keeper-air.jpg)

Every one of these is a number on the command line. [All 18 controls, their defaults and what you see without them](docs/film-look.md)

## Draw it instead

`--path ink` draws the same geometry with outlines and flat tones, the way an animated film does. The cast is held for two frames, the camera moves on every one, and the outline keeps still.

![A child in a yellow raincoat flying a kite, drawn with outlines and flat tones](docs/images/kite.jpg)

```sh
./build/forge render --scene kite --path ink --width 1920 --height 1080 --out kite.png
```

Palettes, stroke weights and all controls: [Ink](docs/ink.md). The scene is [one file](src/kite.cpp). A shot recorded by another program can be drawn or traced from the same files: [Recorded shots](docs/record.md).

## How long a frame takes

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

`python benchmarks/film_look.py measure ./build/forge` fills this table and the one with the cost of each control. The raw times go to `benchmarks/results/film-look.json`. [Older measurements against Cycles, EEVEE and Three.js](#performance)

[Release notes](docs/release-0.2.0.md) · [Watch the film with sound](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Showreel-Music-1080p60.mp4) · [Agent guide](docs/agent.md) · [Scene format](docs/scene-stream.md) · [Frame timings](docs/telemetry.md) · [GPU notebook](https://colab.research.google.com/github/DXtR1337/forge-renderer/blob/v0.1.0/benchmarks/Forge.ipynb) · [Polski](docs/pl.md)

## Direct a film

Direct a shot in JSON, compare cameras in one image and cut a movie without tracing unchanged frames again. Start with [two shots](examples/film.json) that cut on the last glint of a brass ring. The first command estimates work on the CPU. The second makes a small contact sheet. The third needs FFmpeg with libx264 on PATH. Set `"path":"film"` in a project or a shot to use the film path.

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

## Two more scenes

```sh
./forge info
./forge render --scene meridian --out first.png
./forge render --scene eclipse --width 1280 --height 720 --spp 32 --out eclipse.png
```

The first command prints the device and driver limits. The other two trace every ray with the default `packed` path, 960 × 540 and 16 samples per pixel unless you say otherwise. Allow time for the driver to compile the shaders on first use. Existing files are protected unless you pass `--force`. Mesa software rendering also works for small tests.

![Meridian, a brass orrery rendered on a dark optical bench](docs/images/meridian.jpg)

*Meridian* &nbsp; / &nbsp; brass, enamel and a caged incandescent pearl. `--scene chronometer` is the same instrument with finer metal.

![Eclipse, an accretion disk above a basalt causeway](docs/images/eclipse.jpg)

*Eclipse* &nbsp; / &nbsp; a moving beacon, a basalt causeway and a luminous disk. The [lensing shader](shaders/effects.glsl) integrates a bent ray through a rotating disk. See [gallery settings](docs/gallery.md) to reproduce each frame.

## Explore the shot

[Open the offline viewer](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Studio.html) · [T4 measurements](docs/hybrid.md) · [Build the example](examples/hybrid/README.md)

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

The first command writes numbered PNGs. The second sends RGBA frames directly to FFmpeg and renders one eight-second cycle of Meridian. Use `--obj examples/beacon.obj` for a studio orbit or `--input shot.forge` for a [custom animation](docs/scene-stream.md). Use `--nvenc` with a compatible NVIDIA encoder, and `--path film --pipe-p010` for a 10-bit HEVC file. This movie helper uses Python 3.9 or newer and FFmpeg on PATH. The optional negative and print tools also use NumPy.

Each shutter phase gets its own camera, geometry, lights and acceleration structure. Use an odd phase count from 1 to 15 and choose an spp count divisible by it. `--start 95` resumes a procedural animation at frame 95 with the same absolute time and film grain. No previous frames are needed.

## Build from source

Use a C++17 compiler and CMake 3.20 or newer. A system OpenGL driver supplies the API. On Ubuntu, install `build-essential cmake libssl-dev libegl1 libegl-mesa0 libgl1-mesa-dri` for the Mesa path. On Windows, install the Visual Studio C++ desktop tools with the Windows SDK.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix package
```

Run `./package/forge check` to compile the shader variants on the current driver. To include GPU and end-to-end tests in CTest, add `-DFORGE_GPU_TESTS=ON` at configure time. For a small Linux CI test, use `LIBGL_ALWAYS_SOFTWARE=1` with Mesa.

Ready builds: [Windows x64](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/forge-0.2.0-windows-x64.zip) or [Linux x86-64](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/forge-0.2.0-linux-x86_64.tar.gz). They are unsigned. Check them against [SHA-256](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/SHA256SUMS.txt).

## Performance

On a GeForce GTX 1080 at 512 × 288, the median time between **saved** Meridian frames at 12 samples was **168 ms for Forge**, **416 ms for Blender Cycles** and **877 ms for the Three.js path tracer**. EEVEE took 122 ms. A single WebGL raster pass took 46 ms including transfer and saving. The same geometry produces visibly different light transport. [Compare the images, outliers and all sample counts](docs/comparison.md) or [reproduce the run](benchmarks/README.md).

On a **GeForce GTX 1080**, the [first revision](https://github.com/DXtR1337/forge-renderer/tree/22772219c51bd76373aac05e4ac2d542c8c277e8) of the packed kernel rendered the measured frames **4.56× faster on Meridian** and **5.24× faster on Eclipse** than Forge’s reference path. Both raw floating-point sums and display pixels matched. These are short 800 × 450 runs at 12 samples per pixel on one driver. Across whole processes with warm-up, the ratio was 4.02× for each scene.

[Run the benchmark](docs/performance.md) · [Meridian data](docs/benchmarks/meridian-gtx1080.json) · [Eclipse data](docs/benchmarks/eclipse-gtx1080.json)

## Inside a frame

- [Acceleration](src/bvh.cpp) builds separate 12-bin SAH hierarchies for the fixed set and each moving pose. Two 32-byte child records sit together. Packed leaf addresses keep an escape path for coincident faces.
- [Light transport](shaders/trace.glsl) traces a jittered thin-lens camera, direct lighting, glossy and diffuse bounces, alpha cutouts and tinted shadows. Rough reflections use visible GGX normals. Paths are deliberately shallow, with fill lighting and a radiance clamp for stable film work.
- [Film path](src/hybrid.cpp) draws visibility with the rasterizer, once per shutter phase, and shades it in compute. Diffuse light comes from a small [field of probes](shaders/field.glsl), shadows from depth cubes that skip whole clusters outside a face, or from rays in a scene with glass. Reflections are traced once per exposure and reused while they still match.
- [Reconstruction](shaders/reconstruct.glsl) uses normal, depth and albedo guides. `--filter off` bypasses this filter. With an existing Open Image Denoise 2 installation, set `--filter oidn` or `--filter cuda` and pass `--oidn-lib` with the full path to its library. No OIDN files are distributed.
- [Development](shaders/develop.glsl) applies bloom, a display curve and grain. `--pfm` gives you linear RGB before the denoiser and the film curve. `--sums` exposes the full accumulation buffer for comparison.
- [C++ scene API](src/scene.hpp) and [Python example](examples/scene.py) provide two ways to build a custom shot. The executable embeds the default shaders. Developers can supply an explicit `--shaders` override.

## What ships

The release includes the command-line renderer, readable GLSL, source, examples and tests. The demo scenes are original procedural models. There are no game assets, recordings, cloud services or third-party runtimes in the archives. Forge is an offline renderer. The display curve and lighting are designed for art direction. See [the rendering notes](docs/techniques.md) for limits and references.

## Contributing

Start with [the checks and comparison protocol](CONTRIBUTING.md). Please include the scene, driver, command and numerical differences with any performance claim. The [CPU inspector](tools/inspect_scene.py) can check a scene stream without a graphics driver.

Created by **Michał Wiencek** · [DXtR1337](https://github.com/DXtR1337) · [MIT](LICENSE)
