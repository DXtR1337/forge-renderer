# Reproducing the gallery

All images are outputs of the command-line renderer. The geometry, animation, lighting, procedural textures, depth of field, glare, tone curve and grain come from Forge. Meridian and Eclipse below use the optional CPU backend of Open Image Denoise 2.5.0. The Keeper uses the built-in filter. The archive contains no denoiser binaries.

The commands assume an extracted Linux release. The Keeper needs v0.2.0 or newer. Set `OIDN_LIB` to the absolute path of a trusted OIDN 2 library. For PowerShell, use `.\forge.exe` and `"$env:OIDN_LIB"`. To use the built-in GPU filter instead, omit `--filter oidn --oidn-lib "$OIDN_LIB"`. Expect a different noise pattern and fine detail.

## The showreel

[![The Kite, The Keeper and Meridian in motion](images/showreel.webp)](../examples/showreel.json)

Six shots from [one project](../examples/showreel.json), lit and drawn in the same film. Rendering it needs a build from source, FFmpeg and about 300 MB of free disk space. The second command makes the small animation at the top of the README:

```sh
./forge film examples/showreel.json --out showreel.mp4
ffmpeg -i showreel.mp4 -vf "select='if(between(n,0,131)+between(n,240,275),not(mod(n,2)),1)',scale=960:540:flags=lanczos:in_color_matrix=bt709:out_color_matrix=bt601:out_range=tv,setparams=colorspace=smpte170m,hqdn3d=1.2:1.2:2:2" -fps_mode passthrough -c:v libwebp_anim -quality 60 -compression_level 6 -loop 0 showreel.webp
```

`select` keeps every second frame of the three drawn shots, where a drawing lasts two frames anyway. WebP expects the BT.601 matrix, without the conversion the colours come out too light. The MP4 keeps all frames at 1920 × 1080.

## The Keeper

[![The Keeper](images/keeper.jpg)](images/keeper.jpg)

```sh
./forge render --scene keeper --path film --shutter 9 --spp 9 --width 3840 --height 2160 --out keeper.png
```

An old lighthouse keeper, a ship's lantern and heavy rain, in [one file](../src/keeper.cpp). The head is a distance field turned into a mesh with surface nets. Beard, brows and hair are 14,980 tapered fibres that slide along the skin. Pores and wrinkles are stamped into a normal map. The oilskin, the hat and the lantern are swept profiles. Look for the lantern in his eye, the lighthouse behind the rain and the drops on the brim.

`python benchmarks/film_look.py pictures ./forge` renders this frame and every comparison in the README again.

## The Kite

[![The Kite](images/kite.jpg)](images/kite.jpg)

```sh
./forge render --scene kite --path ink --width 3840 --height 2160 --out kite.png
```

A child in a yellow raincoat on a windy hill, in [one file](../src/kite.cpp), drawn by [`--path ink`](ink.md). It needs a build from source: v0.2.0 does not have this path. `python benchmarks/ink.py picture ./forge` renders it again, next to the same frame in light. The reel leads: the hands sit on it and the sleeves reach for the hands. Hair, scarf, coat and grass follow the same gusts.

## Meridian

[![Meridian](images/meridian.jpg)](images/meridian.jpg)

```sh
./forge render --scene meridian --width 1920 --height 1080 --spp 144 --shutter 3 --start 0 --filter oidn --oidn-lib "$OIDN_LIB" --path packed --audit --out meridian.png
```

The instrument is built from [lathed profiles, cylinders, spheres and blocks](../src/geometry.hpp). Look for the graduated dial reflected in the rings and the blurred brass inlays behind it. The rings and their satellites complete a cycle in eight seconds. An explicit reference direction follows the tilted dial through its poles. A [motion test](../tests/core.cpp) follows the mesh for a full cycle and checks the gap between the last and first poses.

## Eclipse

[![Eclipse](images/eclipse.jpg)](images/eclipse.jpg)

```sh
./forge render --scene eclipse --width 1920 --height 1080 --spp 144 --shutter 3 --start 10 --filter oidn --oidn-lib "$OIDN_LIB" --path packed --audit --out eclipse.png
```

A foreground probe passes between the camera and a [procedural accretion disk](../shaders/effects.glsl). The lens integrates a deflected ray and collects emission as it crosses the disk. Strongly deflected rays sample a distant field so the local architecture stays in front of the lens. Surface normals on the water come from four moving waves. The goal is a cinematic shot. No scientific accuracy is implied.

## Export and replay a pose

```sh
./forge export --scene eclipse --start 10 --shutter 3 --out pose.forge
python tools/inspect_scene.py pose.forge --frames 1 --shutter 3 --json
./forge render --input pose.forge --effect horizon --start 10 --shutter 3 --spp 24 --out replay.png
```

The stream stores the camera, stage and mesh for every phase. The shader effect, display frame number and sample count come from the render command. To reproduce the same picture, also match the resolution, filter, samples and driver. The JPEGs in this gallery are compressed copies of the original PNGs.

## Camera study

[With sound](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Showreel-Music-1080p60.mp4) · [Silent MP4](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Showreel-1080p60.mp4) · [600 frame records](../benchmarks/results/t4/reel.csv) · [Measured source](https://github.com/DXtR1337/forge-renderer/tree/c490cb6522d41f08df9d0bb99e42c5a5fec3fedb)

The camera follows the dial, arcs around its moving rings and pushes into a white-hot sphere. The disk of Eclipse takes its place on the cut. The final camera pulls back along the causeway. The film is silent. All 600 frames were traced at 1920 × 1080 with 60 samples per pixel and five shutter phases on one Tesla T4. Every phase receives 12 paths. Intel Open Image Denoise 2.5.1 ran on CUDA. The file plays at 60 fps.

| Shot | Frame numbers, inclusive | Total frame time |
| --- | ---: | ---: |
| Dial | 0–119 | 419.79 s |
| Orbit | 120–359 | 1,051.09 s |
| Horizon | 360–599 | 365.20 s |

The silent and scored versions contain identical video packets. The scored version adds a 48 kHz stereo mix. The [four-second edit](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Cut-1080p60.mp4) uses [two shots](../examples/film.json) with a different camera path.

The sum of `frame_ms` is 1,836.07 seconds. It includes the host, tracing, denoising and blocking image readback. The encoder, final branding and transfer are separate. The published MP4 is an H.264 BT.709 delivery encode made from a 4:4:4 intermediate, with a DXtR corner mark. It has no frame interpolation.

To render the same cameras with a trusted OIDN 2 installation and FFmpeg, use the [streaming script](../examples/reel.py). It exports camera and mesh samples directly into the renderer. The command produces an unbranded encode with different compression settings.

```sh
python examples/reel.py ./forge study.mp4 --fps 60 --width 1920 --height 1080 --spp 60 --shutter 5 --filter cuda --oidn-lib "$OIDN_LIB" --stats tmp-study
```
