# Meridian in the browser

This experimental example pairs [Forge](../../README.md) with a WebGL 2 viewer. Forge traces the fixed studio once. Three.js updates the brass mechanism, four point-light shadows and a second view reflected in the floor. The browser can save the animated geometry, lights, materials and current camera as a one-pose Forge scene.

## Build the standalone file

Use a release build of Forge, Python 3.9 or later with NumPy, Node.js 22 or later and npm. Run these commands from the repository root with the renderer beside the shaders. The output directories and files must be new.

```sh
./forge export --scene meridian --start 95 --frames 6 --shutter 1 --out source.forge
python benchmarks/native/scene_io.py source.forge meridian.forge
python examples/hybrid/test_bake.py
node --test examples/hybrid/test-camera.mjs
python examples/hybrid/bake.py ./forge meridian.forge tmp-lights --atlas
cd benchmarks/three
npm ci --ignore-scripts
npm run viewer
npm run build
cd ../..
python examples/hybrid/pack.py ./forge meridian.forge tmp-lights Forge-Studio.html
```

The [measured atlas path](../../docs/tuning.md) is recommended for this fixture. Remove `--atlas` to run the original separate-face method. The probe cameras share five 648 × 432 images, each containing 81 probes × six faces. In a separate copy of the shaders the baker enables `FORGE_PROBE_ATLAS`. Unused stage rows carry six camera bases and up to 81 origins after the four active lamps. Pixel indexing and the random sequence restart inside every 24 × 24 view. PFM is bottom-up, so unpacking reverses the order of tile rows and preserves the pixels within a tile. The full-size reflection pass stays separate.

To time the two paths and compare all the RGB32F pixels before harmonic projection and cache packing, run `python benchmarks/probes.py --run --forge ./forge --scene meridian.forge --output probes.json`. Remove `--run` to verify the report offline.

Open `Forge-Studio.html` locally in a modern browser with WebGL 2, floating-point targets and DecompressionStream. The first pose is paused. Drag to orbit, use the wheel to dolly and press space to play or pause. The horizontal orbit stays clear of the columns. **G** controls precomputed lighting, **R** controls the live floor reflection. Scrubbing selects a pose in the eight-second loop. The standalone file includes all assets and the MIT notices. No server is required.

Click **↓ .forge** to save one pose, then use the pixel dimensions printed in the viewer or the same aspect ratio at another size. The following example assumes a 16:9 export renamed to `orbit.forge`.

```sh
python tools/inspect_scene.py orbit.forge --frames 1 --shutter 1 --json
./forge render --input orbit.forge --width 1280 --height 720 --spp 48 --audit --out orbit.png
```

To exercise the viewer with a trusted build, install Playwright and pass your local Chrome executable. The check saves desktop and portrait screenshots and inspects both camera exports.

```sh
python examples/hybrid/check_viewer.py Forge-Studio.html tmp-views --chrome "$CHROME_EXE"
```

## What the two passes do

1. `bake.py` removes the moving instrument from the six-pose benchmark scene. It places 405 probes in a 9 × 9 × 5 volume. Each probe receives six 24 × 24 pinhole renders at 16 samples. A black background isolates the fixed surfaces lit by the four lamps. Solid-angle weights project the incident radiance onto nine real spherical harmonics. The clamped cosine kernel gives diffuse band gains of 1, 2/3 and 1/4.
2. A 256 × 256 cubemap with 64 samples per face pixel captures glossy lighting at the center. A latitude-longitude map stores RGB with a shared exponent. The WebGL shader samples the filtered radiance map, interpolates the diffuse field in world space and projects the live mirrored view onto the floor.
3. `pack.py` exports the loop from C++ at 128 times, fits a Fourier series to every other pose and checks the remaining 64. Vertices and normals change in 3D. A new camera sees the same animated object. The exported scene contains the evaluated mesh and a pinhole camera.

The cache captures one fixed lighting rig. Moving an emitter or changing the architecture requires a new bake. Diffuse probes can leak light across thin surfaces. A single glossy probe approximates parallax. The floor is planar and the moving mechanism does not feed back into the indirect field. A full Forge render recomputes transport with the exported geometry. It will look different from the interactive preview.

The experiment follows the division of work described in [Building Afterlight with Astra](https://developers.openai.com/blog/building-afterlight-with-astra). All models, the field generator, shader integration and camera bridge here belong to this example.
