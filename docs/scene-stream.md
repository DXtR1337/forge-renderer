# Feeding Forge from another program

The renderer takes a little-endian stream on a file or stdin. A fixed world is followed by one pose per shutter phase. No seek is needed. The header intentionally matches the film renderer's original 0x46534c41 stream.

[examples/scene.py](../examples/scene.py) builds a masked card, glass panel and moving emissive strip with the Python standard library. Run these commands from the repository root with `forge` on your PATH.

```sh
python examples/scene.py card.forge --frames 12 --shutter 3
python tools/inspect_scene.py card.forge --frames 12 --shutter 3 --json
forge render --input card.forge --frames 12 --shutter 3 --spp 24 --out card.png
```

To inspect the format using a scene generated entirely in C++, try a round trip.

```sh
forge export --scene eclipse --start 13 --frames 2 --shutter 3 --out eclipse.forge
forge render --input eclipse.forge --effect horizon --start 13 --frames 2 --shutter 3 --spp 24 --out eclipse.png
```

Keep the frame count and phase count identical on both sides. Frame indices, output resolution, samples, effects and timing options live outside the stream. `--start` controls the output frame number and grain. When replaying a stream it consumes the first pose in the file. To seek, send poses starting at the desired time.

## On the wire

All scalars occupy four bytes. `u32` is unsigned. `f32` is IEEE binary32. Records have no padding. Use a little-endian host.

| Order | Record | Payload |
| --- | --- | --- |
| 1 | Signature | One u32 equal to 0x46534c41 |
| 2 | Six texture banks | For each edge length 128, 256, 512, 1024, 2048, 4096 write a u32 layer count, then packed RGBA8 rows for each square layer |
| 3 | Materials | A u32 count then that many records of 16 f32 values |
| 4 | Static mesh | One mesh record |
| 5 | Each pose | 144 rows of four f32 values, then the moving mesh record |

**Mesh.** Write two u32 counts, vertices then faces. Follow with all vertices, then all faces. A vertex holds position XYZ, normal XYZ and UV as eight f32 values. Each triangle holds three zero-based u32 vertex indices and a u32 material word. Bits 0 to 12 address the material. The next 18 bits optionally multiply the base color by three squared, normalized 6-bit channel values, red first. A zero tint payload leaves the color intact. Two zero counts form an empty mesh.

**Material.** Use linear RGB values. Each group in the table has four f32 components.

| Offset | Components |
| --- | --- |
| 0 | Base RGB and metalness |
| 4 | Emission RGB and roughness |
| 8 | Four map keys for base RGBA, occlusion/roughness/metalness, tangent normal and emission |
| 12 | Surface kind, alpha cutoff, normal scale, emission map multiplier |

Each map key is an integer-valued float. Use `-1` for absent, otherwise `bank * 4096 + layer`. Both indices start at zero. Base and emission RGB receive a 2.2 power transform. The remaining channels are treated as data. The first supplied row is sampled at V near zero and textures repeat.

| Kind | Treatment |
| --- | --- |
| 0, 1, 2 | Standard material, unlit emitter, brushed metal |
| 3, 4, 5 | Smoked glass, skin, animated glow |
| 6, 7, 8 | Wet stone, green transmission, textured emitter |
| 9 | A glow that adds its emission and hides nothing. No shadow, no light on other things. |
| 10, 11, 12 | Woven cloth, fine sheen, animated ripples on horizontal water |

Metalness picks the glass of kind 3. Above .61 it is a dark visor, from .36 to .61 a watch glass and below that a plain pane. On the film path, kind 4 scatters light below the surface at true scale, so model faces in metres. With a base map it also gets pores. Kind 11 with a base map becomes hair there: strands run along V, so lay the cards out that way.

## Camera and lights

Coordinates are Z up. The horizontal sensor is 36 mm. Write rows 0 to 15 as shown below. Initialize every unused component to zero. The first pixel of the output is at the top left.

| Row | XYZ | W |
| --- | --- | --- |
| 0 | Camera origin | Focal length in mm |
| 1 | Unit camera right | Focus distance in scene units |
| 2 | Unit camera up | Aperture radius, zero for a pinhole |
| 3 | Unit camera forward | Unused |
| 4 | Zenith color | Mist density |
| 5 | Horizon color | Environment intensity |
| 6 | Mist color | Cloud amount |
| 7 | Wetness, saturation, exposure | Bloom amount |
| 8 | Time in seconds, duration, number of lights | Unused |
| 9, 10 | Upper and lower fill | Unused |
| 11, 12 | Sun direction, then sun color | Disk intensity on row 11 |
| 13 to 15 | Effect parameters | See [effects.glsl](../shaders/effects.glsl) |

In the horizon shader, row 13 is the lens centre and capture radius. Row 14 holds the unit disk axis and its brightness. Row 15 contains the angular phase in radians in X. Y above 0.5 selects a distant star field for strongly deflected rays, as in Eclipse. This keeps local architecture out of the distant sky.

For a metre scene, aperture radius is `focal_mm * 0.0005 / f_number`. Camera right is the normalized cross product of forward and world up. Camera up is right crossed with forward.

Light `k` starts at row `16 + 4*k`. Its first row holds position XYZ and radius. A negative radius selects a directional light, with a unit direction in XYZ and the magnitude as angular spread. The second row holds linear RGB and energy. Optional third and fourth rows contain world-space half-width and half-height vectors of a rectangular source. Unused rows must still be written.

W of the third row aims the lamp along the cross product of the third and fourth row. With 0 it shines to all sides. With 1 there and 0 in the fourth W it is a panel: full strength straight ahead, falling with the cosine, nothing behind. With both set it is a spot: at an angle with cosine `c` it gives `clamp(c * W3 + W4, 0, 1)` squared, as in `KHR_lights_punctual`. The maximum light count is 32.

Send the centre pose first. For three phases, send the earlier and later poses next. Higher odd counts add symmetric pairs moving outward. A five-phase frame with 50 spp allocates ten paths to each pose. The first phase controls focus, central geometry and display lighting. The denoiser can integrate guide channels over all phases.

## Checking a stream on the CPU

[inspect_scene.py](../tools/inspect_scene.py) reads to EOF from a file or from `-` without seeking. It checks bounds, material references, camera axes and complete shutter groups. Pass `--frames` to catch missing or extra whole frames. The report includes the first pose, final pose and last central pose. All offsets are in bytes and indices start at zero. A failed check exits with nonzero status and a diagnostic on stderr, or a structured error on stdout with `--json`. This check does not query graphics hardware.

## Limits

Per mesh, at most 20 million vertices and 16 million triangles are accepted. Each GPU storage buffer must also fit the device's block limit shown by `forge info`. Materials are limited to 8192, texture banks to 1024 layers each and combined raw textures to 1 GiB. Peak host memory and device memory can be substantially higher. Inspect untrusted inputs before feeding them to a GPU driver.

## Output formats

| Output | Contents |
| --- | --- |
| `--out shot.png` | RGB8 display frame, sRGB tag, stored DEFLATE blocks |
| `--out shot.rgba` or `--out -` | Contiguous RGBA8 rows from the top left, alpha 255, no header |
| `--pfm shot.pfm` | Linear RGB32F from the bottom left, normalized by spp, before denoising and the display curve |
| `--sums shot.f32` | Top-down RGBA32F sums with a squared luminance sum in A, for numerical comparisons |

The linear output retains the renderer's highlight clamp and art-directed lighting. PFM is useful for compositing and grading. To compare traversal kernels, use the four-component sums so that the comparison also covers variance.
