# A PNG you can relight

[Open the demo](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Darkroom.html) · [Blank reader](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Reader.html) · [Record a negative](negative.md) · [Direct the light](agent.md#solve-a-light-change)

Download the HTML and open it locally in a modern browser. Drag an editable PNG into the reader. Pick a look, hold the space bar to compare with the original exposure, then export another editable PNG. A standard image viewer displays the cover. The reader also opens the lighting layers and saved controls. Recompressing the picture or posting it through a service that strips metadata can remove these layers. Keep the original file.

## Choose a print

| Meridian file | Size | What survives a round trip |
| --- | ---: | --- |
| [Live](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Live.png) | 30,326,707 B | Every preview code, nine shutter phases and four RGB groups |
| [Stage](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Stage.png) | 33,790,359 B | Live plus the complete original scene for all nine poses |
| [Compact Stage](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Compact.png) | 27,063,064 B | Scene, cover and three exact preview instants. Six instants are approximate |
| [Master](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Master.png) | 167,350,159 B | Live and the original 223,948,944-byte floating-point negative |
| [Original negative](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian.fneg) | 223,948,944 B | Scene-linear light data used to produce these files |

Stage is independent of preview quality. You can include a scene in a Master. The original lighting grade stays separate from the geometry. A re-render starts with the stored scene lights. To reproduce a grade exactly, open the matching negative and saved settings. The film command uses the middle pose of a Stage PNG and can animate a new camera over it.

### Try it

Run from the root of an extracted release. Use Python and NumPy for packing, recovery and development. Open the blank reader offline for a visual check. The CLI will refuse to replace existing output files.

```sh
python tools/lightprint.py pack Meridian.fneg my-live.png
python tools/lightprint.py pack Meridian.fneg my-master.png --master
python tools/lightprint.py recover my-master.png --negative restored.fneg
python tools/lightprint.py compact Meridian-Stage.png small.png
python tools/lightprint.py recover small.png --scene recovered.forge
python tools/lightprint.py reader small.html --embed small.png
./forge export --input small.png --out motion.glb
./forge render --input small.png --orbit 217 --distance 0.94 --spp 45 --out reverse.png
```

[Motion GLB](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Motion.glb) · [Reverse view at 432 samples per pixel](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Reverse.png) · [Motion validation](film-tests.md)

For a new capture, pass the matching one-exposure `.forge` stream to `pack` with `--scene`. Add `--recipe grade.json` to save a look and bake it into the cover. A conversion with `compact` intentionally drops Master residuals from the new copy. Keep the Master if you need to recover the original negative. The reader checks content digests for consistency. They provide no information about the sender.

## What Compact saves

We converted the released Stage file directly, preserving the cover, 3D stream and the earliest, middle and latest preview taps. The four compressed preview streams shrank from 29,430,674 to 22,703,379 bytes (22.86%). The entire PNG shrank by 19.91%. On a Windows CPU, five alternating pairs gave median encode times of 2.611 and 1.655 seconds and decode times of 0.328 and 0.635 seconds respectively. These timings isolate the proxy transformations. Compact takes longer to open in this test.

Display-domain PSNR relative to developing the original negative, using [the same 8-bit print curve](../tools/negative.py) at 960 × 540. The last column is the worst individual Compact phase. With all phases combined, the absolute error of 99% of RGB values was at most two levels in Compact under all three tests.

| Lamp gains | Live, full shutter | Compact, full shutter | Compact, worst single tap |
| --- | ---: | ---: | ---: |
| Neutral | 58.23 dB | 53.35 dB | 45.62 dB |
| A ×8 | 57.33 dB | 52.60 dB | 43.57 dB |
| B ×8 | 56.25 dB | 51.37 dB | 41.50 dB |

Use Live for fine adjustments to individual phases. Keep a Master or the original negative for precise output. These measurements describe this single exposure. [Results](../benchmarks/results/agent/compact.json) · [Browser round trips](../benchmarks/results/agent/browsers.json)

```sh
python benchmarks/compact.py --verify benchmarks/results/agent/compact.json
python benchmarks/compact.py --measure Meridian.fneg Meridian-Stage.png Meridian-Compact.png --output measured.json
node tests/print-reader.mjs Meridian-Grade.json Meridian-Stage.png Meridian-Compact.png
```

The Node test uses the browser codec and grade validator with Node 22 or newer. Offline checks on Linux covered Chromium 143 and Firefox 144 with an embedded Compact file, plus WebKit 26 with the standalone reader. Each changed a look, saved a print and reloaded it, then recovered the same scene without HTTP requests. This does not establish compatibility with every browser version or mobile platform.

## Storage

The [writer](../tools/lightprint.py), [browser codec](../tools/lightprint.js) and [scene codec](../tools/stage.py) define this version. All six chunk families are private ancillary chunks with an uppercase fourth letter under the [PNG naming rules](https://www.w3.org/TR/png-3/#5Chunk-naming-conventions). PNG chunk lengths and CRCs use network byte order. Custom binary fields use little-endian order.

- `fgHD` identifies FGP1 or FGP2, Master and Stage flags, SHA-256 of the source and decoded preview, the negative header and a phase table. A Master also includes its decoding table.
- `fgPV` stores four deflated streams for lamp A, lamp B, emission and remaining light. The preview uses a logarithmic 8-bit code. The byte transforms use a green predictor and horizontal differences.
- `fgPQ` replaces those four streams in FGP2. Compact accepts five, seven or nine phases. It keeps both ends and the centre, then pairs adjacent remaining phases in time order. Pair means and quantized colour differences take the place of the other codes. Converting an existing print operates on its codes to avoid platform-specific logarithm rounding.
- `fgSC` optionally carries the FGS1 scene. The codec keeps literal spans and groups face or vertex words by attribute. It predicts compatible poses and delta-codes changes within each attribute stream. Scene extraction checks the restored size, CRC and SHA-256. The native reader validates geometry separately. The browser keeps this chunk as a Blob slice until requested.
- `fgED` optionally stores a compressed `forge-grade/1` recipe including brush weights, mask and settings. The source digest binds it to a particular exposure.
- `fgRX` strips in a Master allow exact reconstruction of the original floating-point bit patterns. Each strip stores differences from a predictor and is checked before use.

The compact preview has a decoded limit of 80 MiB. The optional restored scene is limited to 64 MiB. The number of scene spans has a tight upper bound of three per static or moving block, hence 30 for a static world and nine poses. See [the format tests](../tests/stage.py).
