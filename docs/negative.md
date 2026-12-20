# Forge Darkroom

[Open the editor offline](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Darkroom.html) · [Full Meridian negative · 214 MiB](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian.fneg) · [Capture recipe](../examples/shutter.py)

Hold a single instant still on the brass ring while the rest of the clock sweeps through a long exposure. Give the first flash a blue tint and the last one a warm tint. Then change which moment appears inside the painted area. All three edits use the same path samples.

[Editable PNG format](lightprint.md) · [Measure or solve a grade](agent.md#solve-a-light-change)

## Try it in a browser

1. Download the HTML and open it in a modern browser. It contains the preview, the editor and every time slice. There is no server or external data request.
2. Select **Two flashes**, then **Freeze**. Paint a line across a moving part. Choose different thumbnails to move the moment inside the mask. **Erase** restores the background exposure and **Undo** reverts the last mask stroke.
3. Pick **View** and choose a shutter shape. The two lamp groups, emissive materials and remaining radiance have separate colour and gain controls. Holding the original button or the space bar shows the neutral preview.
4. Save **PNG** for a quick image. **Save grade** exports the per-phase RGB gains, the single mask and the editor settings. You can apply the grade at full precision with the original negative. The file fingerprint prevents applying a mask to the wrong exposure by accident.

The demo takes the orbit camera from frame 250 of the [camera study](gallery.md#camera-study). Time is centred at 25/6 seconds with a deliberately long 1/6 second shutter. Nine camera and geometry poses receive 192 paths each. The 960 × 540 negative records 1,728 paths per pixel. The viewer opens on the neutral print. The miniatures and exposure displacements come from actual recorded phases.

## Capture your own

The native renderer requires OpenGL 4.5. The reader needs Python 3.9 or later and NumPy for pixel operations. Metadata inspection uses only the standard library. The editor runs offline and uses Canvas 2D with a compact logarithmic preview. It has no WebGL dependency.

```sh
./forge render --scene meridian --width 640 --height 360 --fps 6 --start 25 --exposure 1 --spp 144 --shutter 9 --negative clock.fneg --pfm raw.pfm --out clock.png
python tools/negative.py clock.fneg
python tools/negative.py clock.fneg --html clock.html
python tools/negative.py clock.fneg --out neutral.pfm
```

For the exact release camera, use `python examples/shutter.py ./forge tmp-negative`. Add `--small` for a 256 × 144 smoke test. Both variants check neutral replay against the original PFM. Windows users can substitute `.\forge.exe` for `./forge`. Use an empty output location. To replay a grade downloaded from the provided editor, use the matching `Meridian.fneg` release asset.

```sh
python tools/negative.py Meridian.fneg --recipe forge-25.json --out my-print.pfm
python tools/negative.py Meridian.fneg --recipe forge-25.json --out my-print.png
```

A negative needs `72 + shutter × (8 + 48 × width × height)` bytes per frame. A five-phase Full HD frame costs about 475 MiB. The native writer checks free space, reads four planes per phase and uses one scratch plane on the CPU. Enable it for the shots you intend to edit. The normal renderer allocates no negative images. For a capture, one three-layer image array occupies binding 5. Even with tile hints the integrator now uses six image units, seven storage buffers and one 2,304-byte uniform block for the stage. `forge info` reports the device limits. With capture enabled, `frame_ms` includes this additional transfer and streaming work. GPU trace timestamps exclude it.

## What changes in the transport

The [direct lighting estimator](../shaders/surface.glsl) records the light selected by its weighted random draw. [Path tracing](../shaders/trace.glsl) routes each visible estimate to a group after material weighting, bounce throughput, visibility, transmittance and the original highlight limits. This includes contributions at later bounces. Recording uses no extra random draws. Material emission is a third layer. The balance contains the environment, haze, ambient fill, unassigned lamps and other residuals.

The lamp arguments are hexadecimal masks with up to eight digits. Bit zero denotes the first stage light. The default `--light-a 31` selects slots 0, 4 and 5, the warm lights in Meridian. The default B mask is the 32-bit complement of A. Use `--light-a 1 --light-b 2` to isolate the first two lamps and leave all others in the balance. Keep slot assignment consistent throughout the shutter. A and B cannot overlap. Screen-space jet and ember effects are unsupported with capture enabled.

At every pixel the raw negative stores the running RGB sum after each phase. Subtract the preceding sum to recover that phase's total. The three recorded light layers are already per-phase. Subtract those from the phase total to obtain the residual. Each RGB gain in the grade multiplies the corresponding layer. The reader starts with the final sum and adds signed changes in linear space.

```text
print = (final_sum + sum_over_phases_and_layers((gain - 1) * layer_sum)) / spp
gain  = background * (1 - mask) + painted * mask
```

Unit gains recover the final sum directly, including its rounding. The viewer normalizes the shutter weights using the actual sample counts. A mask value of 255 selects the painted grade. The controls select a single instant for the entire painted region. Only the recorded times, lens, visibility and light samples are available. Moving a light, revealing an occluded object or introducing a new emitter requires a new capture.

Light selection probabilities and nonlinear path clamps are fixed at capture time. Large gain changes can expose noise, and few phases can produce visible strobing. A new path trace with different lamp powers can choose different paths. The compact preview quantizes each contribution to eight logarithmic bits. The PFM replay uses the original RGB32F data. The editor and reader's PNG use a common compact display curve. Forge's native final image also has its own denoising, glare, mist and film treatment.

## File layout

All numeric fields are little-endian. The [writer](../src/negative.hpp) and [reader](../tools/negative.py) implement version 1. Binary data stays top-down with interleaved RGB channels inside each plane.

| Offset | Type | Field |
| ---: | --- | --- |
| 0 | 8 bytes | `FGENEG1` followed by LF |
| 8 | 8 × uint32 | Width, height, samples, phases, frame, fps, masks A and B |
| 40 | 4 × float32 | Shutter fraction, saturation, exposure gain, bloom |
| 56 | 2 × uint32 | Three channels and four planes |
| 64 | Repeating | Phase records, centre first, then −1, +1, −2, +2, … |
| Last 8 bytes | 8 bytes | `FGENEND` followed by LF, written on success |

Each phase begins with its sample count as uint32 and its stage time as float32. Four full RGB32F planes follow in order. The first is the cumulative beauty, followed by A, B and emission for that phase. A `forge-grade/1` recipe carries the negative SHA-256 in `source`, two arrays `gain` and `paint` of shape `[chronological phase][A, B, emission, residual][R, G, B]`, and a null or base64-encoded byte mask. The browser also records `settings` to restore its controls. Programmatic grades only need the numeric data for the Python reader.

## Validation

- [Renderer tests](../tests/render.py) compare the last recorded RGB sum against all RGB channels of the RGBA32F accumulator. A second test relights a wall with one active lamp per phase and independently traces it using the changed powers. The largest linear error per channel on the T4 was 8.13 × 10⁻⁹. This controlled case keeps light sampling and clamping fixed.
- [Reader tests](../tests/negative.py) exercise unequal sample counts, temporal order, known mask values, invalid metadata, truncated files and non-finite pixels.
- [Browser checks](../benchmarks/check_darkroom.py) exercise mouse, touch, bilingual labels, reference view, undo, grade replay and PNG export in Chromium. They require Playwright.
- The [T4 demo](../benchmarks/results/t4/negative.json) took 30.953 s from frame start to display readback. Its neutral PFM matched the original file byte for byte. The original exposure and PFM digests are recorded alongside the timings.
