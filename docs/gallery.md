# Reproducing the gallery

Both images are outputs of the command-line renderer. The geometry, animation, lighting, procedural textures, depth of field, glare, tone curve and grain come from Forge. The frames below use the optional CPU backend of Open Image Denoise 2.5.0. The archive contains no denoiser binaries.

The commands assume an extracted Linux release. Set `OIDN_LIB` to the absolute path of a trusted OIDN 2 library. For PowerShell, use `.\forge.exe` and `"$env:OIDN_LIB"`. To use the built-in GPU filter instead, omit `--filter oidn --oidn-lib "$OIDN_LIB"`. Expect a different noise pattern and fine detail.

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
