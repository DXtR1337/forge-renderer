# Forge · C++ / OpenGL

[![Fourteen seconds of film: a child flies a kite, drawn with outlines and flat tones; an old lighthouse keeper stands in the rain, first lit by his lantern, then drawn; a brass instrument turns](docs/images/showreel.webp)](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/Forge-Keeper-2160p24.mp4)

*The Kite*, drawn. *The Keeper*, lit and then drawn. *Meridian*, lit. This is [one JSON file](examples/showreel.json) and the scenes that come with Forge. Click the picture for the film of The Keeper in 4K.

**An offline renderer for short films, written in C++17 and GLSL.** It lights a scene like a camera would see it, or draws the same scene with outlines and flat tones, like an animated film. It runs on OpenGL 4.5 compute shaders, without an engine or ray tracing hardware. It grew out of the tools used to make *Borrowed Time*.

[![Build and verify](https://github.com/DXtR1337/forge-renderer/actions/workflows/ci.yml/badge.svg)](https://github.com/DXtR1337/forge-renderer/actions/workflows/ci.yml)
[![License](https://img.shields.io/badge/license-MIT-43766b)](LICENSE)

| Lit, `--path film` | Drawn, `--path ink` |
|:---:|:---:|
| <a href="docs/images/keeper.jpg"><img src="docs/images/keeper.jpg" alt="An old lighthouse keeper in a yellow oilskin, lit by a brass lantern in the rain" width="420"></a> | <a href="docs/images/kite.jpg"><img src="docs/images/kite.jpg" alt="A child in a yellow raincoat flying a kite, drawn with outlines and flat tones" width="420"></a> |
| *The Keeper*, [one C++ file](src/keeper.cpp) | *The Kite*, [one C++ file](src/kite.cpp) |

Both frames come straight from the program. There are no models or textures to download. The first line builds Forge and runs its tests, the other two render these pictures:

```sh
cmake --workflow --preset release
./build/forge render --scene kite --path ink --width 1920 --height 1080 --out kite.png
./build/forge render --scene keeper --path film --shutter 9 --width 1920 --height 1080 --out keeper.png
```

You need a C++17 compiler, CMake 3.25 and an OpenGL 4.5 driver, on Windows or Linux. Further down the program is just `./forge`. [Packages, older CMake and ready builds](#build-from-source)

[Watch The Keeper in motion, in 4K](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/Forge-Keeper-2160p24.mp4) · [Measurements](docs/performance.md) · [Agent guide](docs/agent.md) · [Blender](docs/blender.md) · [Scene format](docs/scene-stream.md) · [Frame timings](docs/telemetry.md) · [GPU notebook](https://colab.research.google.com/github/DXtR1337/forge-renderer/blob/v0.1.0/benchmarks/Forge.ipynb) · [Release notes](docs/release-0.2.0.md) · [Polski](docs/pl.md)

## Performance

How long does one minute of film take, from the start of the program to a finished MP4?

<!-- minute-table -->
| Scene | How | Size | One frame | One minute of film, saved |
|---|---|---:|---:|---:|
| The Kite | Drawn, `--path ink` | 1920 × 1080 | 57 ms | **1 min 23 s** |
| The Kite | Drawn, `--path ink` | 3840 × 2160 | 112 ms | **2 min 43 s** |
| Meridian | Lit, `--path film`, 9 shutter phases | 1920 × 1080 | 141 ms | **3 min 25 s** |
| The Keeper | Lit, `--path film`, 9 shutter phases | 1920 × 1080 | 317 ms | **7 min 45 s** |

Tesla T4, driver 580.82.07, Intel(R) Xeon(R) CPU @ 2.00GHz, 8 threads. H.264, encoded on the same card.
<!-- /minute-table -->

One minute is 1,440 frames. The time includes loading, shaders, animation and encoding. *One frame* is the mean of all but the first, from its pose to the pixels in memory. Each row is one run on a machine with next to no other work. A scene of your own will take a different time.

[The lit path in 4K, the path tracer and what is timed](docs/performance.md) · [Raw data, every frame](docs/benchmarks/minute.json)

```sh
python benchmarks/minute.py measure ./build/forge
python tools/film.py ./build/forge kite.mp4 --scene kite --path ink --frames 1440 --width 1920 --height 1080 --pipe-nv12 --nvenc
```

The first line measures everything again and fills the table. The second makes one of the films. Both need Python 3.9 and FFmpeg. Without an NVIDIA encoder, add `--software` to the first and drop `--nvenc` from the second.

### Next to Blender and Three.js

The path tracer, Meridian, 512 × 288, 12 samples, on a GeForce GTX 1080. Median time between two saved frames, published with v0.1.0 on 20 December 2026:

| Forge | Blender Cycles | Three.js path tracer | Blender EEVEE | Three.js, one raster pass |
|---:|---:|---:|---:|---:|
| 168 ms | 416 ms | 877 ms | 122 ms | 46 ms |

The geometry is the same, the light is not: each renderer computes it in its own way, and the pictures differ. These are times of an export, at a size far below the table above. On 31 December v0.1.0 and the current code took turns on the same card, without the other renderers. Both needed 113 ms and wrote the same bytes ([raw data](docs/benchmarks/packed-since-0.1.0.json)). The path tracer is as fast as it was then. Why both beat the 168 ms of that session we do not know, and the other renderers were not measured again, so do not put the 113 ms next to them.

[Compare the images, outliers and all sample counts](docs/comparison.md) · [Reproduce the run](benchmarks/README.md)

## Draw it

`--path ink` takes the geometry of a scene and none of its light transport. The same frame of *The Kite*, lit on the left and drawn on the right:

![The child with the kite, lit like clay on the left and drawn with outlines on the right](docs/images/kite-both.jpg)

- The outline is a smooth curve where two materials meet. It keeps still while the camera creeps.
- Light falls in two flat tones with a painted border. A third one fills the deepest shade.
- One drawing of the cast lasts two frames, the camera moves on every one.

In a scene of your own it knows one key light, no reflections and no motion blur. Palettes, stroke weights, all controls and all limits: [Ink](docs/ink.md).

Forge also draws shots that another program recorded: figures with bones and a painted face, sets with lamps, mirrors and wet floors. A whole film can arrive through a pipe, shot after shot, and leave through another one into an encoder. The [record format](docs/record.md) comes with [an example that builds its own shot](examples/record.py).

## Light it

`--path film` rasterizes what the camera sees, caches slow light and then finishes the frame like a camera and a print would. Left: the same path with [`--look classic`](docs/film-look.md). Right: as it comes.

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

## From Blender

![An anglerfish hunts under water, lit in the first shot and drawn in the second](docs/images/lure.webp)

*The Lure* is a Blender scene with an armature, shape keys, two cameras and lamps of four kinds. Forge reads it from [one GLB file](examples/lure.glb), so you can render it without Blender:

```sh
./build/forge render --gltf examples/lure.glb --camera Wide --path film --start 20 --width 1920 --height 1080 --out lure.png
./build/forge film examples/lure.json --out lure.mp4
```

The second line makes the film above, with one shot lit and one drawn. It needs FFmpeg.

A [small add-on](docs/blender.md) for Blender 5.2 exports your scene and starts Forge with one button, for a picture or for the whole film. Cameras bound to markers cut it. What does not survive the way, such as procedural materials or hair, is listed after every render. Any other program that writes glTF works too: [what is read and what is not](docs/gltf.md). This needs a build from the current source.

## Direct a film

Direct a shot in JSON, compare cameras in one image and cut a movie without tracing unchanged frames again. Start with [two shots](examples/film.json) that cut on the last glint of a brass ring. The first command estimates work on the CPU. The second makes a small contact sheet. The third needs FFmpeg with libx264 on PATH. Set `"path":"film"` in a project or a shot to use the film path, or `"path":"ink"` to draw it. One film can hold both: [this example](examples/lit-and-drawn.json) cuts from a lit shot to a drawing of the same moment. Drawn shots need a build from the current source. [All fields of a shot](docs/agent.md#shot-controls)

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
./forge render --obj examples/beacon.obj --spp 60 --shutter 5 --out frame.png --pfm light.pfm
```

The studio scales a Wavefront OBJ to the turntable, lights it and animates a camera orbit. Y is up by default, `--up z` changes that. Positions, UVs, normals, negative indices and convex polygons are supported. Triangulate concave faces first. The importer recognizes `usemtl` names `gold`, `ceramic`, `onyx`, `silver`, `glass`, `light` and `copper`. Other names use brushed blue-grey metal. The loader reads only the OBJ. For textured materials, use [glTF](docs/gltf.md) or the [binary scene interface](docs/scene-stream.md).

## Animate

```sh
./forge render --frames 24 --fps 24 --spp 15 --shutter 3 --out take.png
python tools/film.py ./forge take.mp4 --frames 192 --fps 24 --spp 24 --shutter 3
```

The first command writes numbered PNGs. The second sends RGBA frames directly to FFmpeg and renders one eight-second cycle of Meridian. Use `--obj examples/beacon.obj` for a studio orbit or `--input shot.forge` for a [custom animation](docs/scene-stream.md). Use `--nvenc` with a compatible NVIDIA encoder, and `--path film --pipe-p010` for a 10-bit HEVC file. This movie helper uses Python 3.9 or newer and FFmpeg on PATH. The optional negative and print tools also use NumPy.

Each shutter phase gets its own camera, geometry, lights and acceleration structure. Use an odd phase count from 1 to 15 and choose an spp count divisible by it. `--start 95` resumes a procedural animation at frame 95 with the same absolute time and film grain. No previous frames are needed.

## Build from source

`cmake --workflow --preset release` needs CMake 3.25. It configures, builds and runs the tests that need no graphics card. The same steps one by one work from CMake 3.20 on, and Visual Studio then puts the program in `build/Release`. A system OpenGL driver supplies the API. On Ubuntu, install `build-essential cmake libssl-dev libegl1 libegl-mesa0 libgl1-mesa-dri` for the Mesa path. On Windows, install the Visual Studio C++ desktop tools with the Windows SDK.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel 4
ctest --test-dir build -C Release --output-on-failure
cmake --install build --config Release --prefix package
```

Run `./package/forge check` to compile the shader variants on the current driver. To include GPU and end-to-end tests in CTest, add `-DFORGE_GPU_TESTS=ON` at configure time. For a small Linux CI test, use `LIBGL_ALWAYS_SOFTWARE=1` with Mesa.

Ready builds of v0.2.0, which does not have `--path ink`, `--record` and `--gltf` yet: [Windows x64](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/forge-0.2.0-windows-x64.zip) or [Linux x86-64](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/forge-0.2.0-linux-x86_64.tar.gz). They are unsigned. Check them against [SHA-256](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/SHA256SUMS.txt).

## Inside a frame

- [Acceleration](src/bvh.cpp) builds separate 12-bin SAH hierarchies for the fixed set and each moving pose. Two 32-byte child records sit together. Packed leaf addresses keep an escape path for coincident faces.
- [Light transport](shaders/trace.glsl) traces a jittered thin-lens camera, direct lighting, glossy and diffuse bounces, alpha cutouts and tinted shadows. Rough reflections use visible GGX normals. Paths are deliberately shallow, with fill lighting and a radiance clamp for stable film work.
- [Film path](src/hybrid.cpp) draws visibility with the rasterizer, once per shutter phase, and shades it in compute. Diffuse light comes from a small [field of probes](shaders/field.glsl), shadows from depth cubes that skip whole clusters outside a face, or from rays in a scene with glass. Reflections are traced once per exposure and reused while they still match.
- [Drawn path](src/ink.cpp) finds which material covers each sample, smooths light inside every material, splits it into tones and lays strokes where two materials or two depths meet. [The six passes](docs/ink.md#how-a-frame-is-made)
- [Reconstruction](shaders/reconstruct.glsl) uses normal, depth and albedo guides. `--filter off` bypasses this filter. With an existing Open Image Denoise 2 installation, set `--filter oidn` or `--filter cuda` and pass `--oidn-lib` with the full path to its library. No OIDN files are distributed.
- [Development](shaders/develop.glsl) applies bloom, a display curve and grain. `--pfm` gives you linear RGB before the denoiser and the film curve. `--sums` exposes the full accumulation buffer for comparison.
- [C++ scene API](src/scene.hpp) and [Python example](examples/scene.py) provide two ways to build a custom shot. The executable embeds the default shaders. Developers can supply an explicit `--shaders` override.

## What ships

The release includes the command-line renderer, readable GLSL, source, examples and tests. The demo scenes are original procedural models. There are no game assets, recordings, cloud services or third-party runtimes in the archives. Forge is an offline renderer. The display curve and lighting are designed for art direction. See [the rendering notes](docs/techniques.md) for limits and references.

## Contributing

Start with [the checks and comparison protocol](CONTRIBUTING.md). Please include the scene, driver, command and numerical differences with any performance claim. The [CPU inspector](tools/inspect_scene.py) can check a scene stream without a graphics driver.

Created by **Michał Wiencek** · [DXtR1337](https://github.com/DXtR1337) · [MIT](LICENSE)
