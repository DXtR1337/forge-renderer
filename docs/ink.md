# Ink

`--path ink` draws a scene the way an animated film does: an outline, flat tones with a painted border between them, and a thin rim of light. Light and shade are the two that matter. A third, deeper tone fills what faces furthest away from the lamp. Nothing is traced. The geometry is the same as on every other path, so a scene can be rendered both ways.

```sh
./build/forge render --scene kite --path ink --width 1920 --height 1080 --out kite.png
./build/forge render --scene kite --path ink --width 1920 --height 1080 --frames 192 --pipe-nv12 --out - | ffmpeg -f rawvideo -pix_fmt nv12 -s 1920x1080 -r 24 -i - kite.mp4
./build/forge render --scene keeper --path ink --ink line=1.4,grain=0 --out keeper-ink.png
```

![A child in a yellow raincoat flying a kite, drawn with outlines and flat tones](images/kite.jpg)

`kite` is made for this path. Other scenes work too: their materials get a palette from their own colour and the light around them. The exception is `eclipse`, whose black hole is a screen effect of the tracer.

## Controls

`--ink KEY=N[,KEY=N]`, values from 0 to 100.

| Key | Default | What it does | What you see at 0 |
|---|---|---|---|
| `line` | 1 | Width of the strokes. | No outlines, only painted borders. |
| `boil` | 1 | How unevenly the pen presses. It changes with each drawing. | Even strokes, as if printed. |
| `tone` | 1 | How far the lighting is smoothed before it is split in two. | Every fold leaves its own small shadow. |
| `patch` | 1 | Smallest patch of a tone that is kept, relative to the figure. | Specks of light and shade. |
| `gap` | 1 | How deep a step inside one material has to be before it gets a stroke: at 1, 2 cm up to 5 m from the camera and 0.4% of the distance beyond. | A stroke at every small step. |
| `rim` | 1 | Width of the rim light. | None. |
| `shadow` | 1 | Shadows cast along the key light. Any number above 0 is on. | Only the side of a thing that looks away from the light is dark. |
| `mist` | 1 | Fades distant things into the colour of the scene's fog. | Far hills as strong as the foreground. |
| `bloom` | 1 | Soft glow around bright areas. | None. |
| `grain` | 1 | Paper grain, new in every frame. | Clean colour. |
| `vignette` | 1 | Falloff towards the corners. | Even corners. |
| `hold` | 2 | How many frames share one drawing of the cast. The camera moves on every frame. | `1` draws the cast on every frame. |

## Colours

A scene in C++ gives every material an `InkStyle` (`src/scene.hpp`). From outside, `--ink-style FILE` changes the ones you name:

```json
{"materials": [
  {"index": 0, "light": "#f4bf3f", "shade": "#d68a3c", "deep": "#a35f38", "line": "#5a3424"},
  {"index": 31, "light": "#5b4653", "flat": true, "weight": -1, "fine": 5}
]}
```

| Field | Default | Meaning |
|---|---|---|
| `light`, `shade`, `deep` | from the material | The colour in light, in shade and where neither lamp nor sky reaches. |
| `line` | darkened shade | Colour of the stroke. Where two materials meet, the darker of the two draws it. |
| `edge` | .05 | Cosine to the key light where light turns into shade. Raise it to shade more. |
| `deep_edge` | -.55 | The same for the deep tone. |
| `weight` | 1, or .7 if the material glows | Width of the stroke. `0` draws none of its own, so clouds and grass meet as plain colour, but a figure in front of them keeps its outline. Below `0` nothing is drawn on either side: eyes and a blush on a face, a string in front of a coat. |
| `rim` | 1 | Width of the rim light on this material. Only the moving mesh has one. |
| `fine` | 0 | Keeps thin shapes. The smoothing that makes a border calm also swallows a string or the tip of a leaf. Try 1 for hair and grass, 5 for a line half a pixel wide. |
| `flat` | false, or true if the material glows | Takes no light at all. Eyes, printed letters, a distant sea. |

Strokes follow materials. Two fingers side by side, two locks of hair or the two halves of a coat need two materials to get a line between them, even if both have the same colours.

## In a movie

`path` in a [movie project](agent.md#build-a-sequence) takes `ink` for the whole film or for one shot, so a drawn shot can follow a lit one. [`examples/lit-and-drawn.json`](../examples/lit-and-drawn.json) cuts from The Keeper in the light of his lantern to a drawing of the same moment, and then to The Kite:

```json
{"id":"drawn","scene":"keeper","seconds":2,"path":"ink","ink_style":"keeper-ink.json"},
{"id":"kite","scene":"kite","seconds":3,"path":"ink","ink":{"line":1.2,"hold":3}}
```

```sh
./build/forge preview examples/lit-and-drawn.json
./build/forge film examples/lit-and-drawn.json
```

- `ink` takes the keys of the table above. Set next to `shots`, it is the start for every drawn shot, and a shot changes only the keys it names. `ink_style` names a palette inside the project folder.
- `orbit`, `zoom`, `roll`, `track`, `at`, `macro`, `speed`, `trim` and `reverse` work as in a lit shot. A tracked lamp or surface is the one of the drawing on screen, so it does not tremble while a drawing is held.
- `ev` and `fstop` belong to a lens and are refused. `light` can make another lamp the strongest, but it does not brighten the paint.
- Only frames that changed are drawn again. Every drawn shot starts its own renderer, so many short cuts cost more than one long shot.

## How a frame is made

A drawing is posed once and held. The camera, the lamps and the air of the frames in between are computed without the mesh, and the mesh of the next drawing is made on another thread while the card works. This holds for the built-in scenes and for `--obj`. A stream from `--input` brings a whole pose with every frame, and a record has threads of its own.

1. **Visibility.** A map twice as wide and twice as high as the frame holds the nearest triangle. Vertices are rounded to 1/16384 of a sample and the fragment shader decides by the exact edges. The four samples of a pixel never share a column or a row, and the pattern shifts from pixel to pixel. A plain grid moves an upright edge in steps of half a pixel, and an outline would tremble while the camera creeps.
2. **One lighting value per pixel**: the cosine to the strongest lamp, with a shadow from one of two maps, one around the cast and one around the set.
3. **Fields.** A field is one material on the moving or on the fixed mesh. A blur along the rows and one along the columns each collect the first eight fields they meet, from the pixel outwards, and keep the four strongest with their coverage. The border between two fields lies where their coverage is equal, which is a smooth curve.
4. **Tones.** The lighting is blurred inside its own field, split in two, stripped of small patches and blurred once more, so the border between light and shade is one calm line.
5. **Line and paint.** Four samples per pixel, each with a soft border half a pixel wide, so an edge without a stroke also moves evenly. Steps in depth inside one field get a lighter stroke.
6. **Finish.** Glow, grain, vignette, and NV12 or P010 for a video.

The formulas for the width of a stroke, the turn of a tone and the rim are in `shaders/ink.glsl`. That file uses no images or buffers.

## What it costs

| Scene | How | 1080p, card | 1080p, frame | 2160p, card | 2160p, frame |
|---|---|---:|---:|---:|---:|
| Kite | a new drawing in every frame | 25 ms | 67 ms | 71 ms | 132 ms |
| Kite | drawn on twos, the default | 23 ms | 61 ms | 72 ms | 128 ms |
| Keeper | drawn on twos, the default | 30 ms | 74 ms | 116 ms | 176 ms |

Card and driver: Tesla T4, driver 580.82.07. Mean of 24 consecutive frames after 4 for warm-up. *Frame* runs from the first command to the pixels in memory and includes the animation of the mesh on the processor.

## Limits

- One key light: the strongest lamp at the moving mesh, taken as a direction. The strongest one behind it gives the rim. A lamp inside the moving mesh shines from all sides and counts less the deeper it sits.
- Glass and glowing layers (kinds 3, 7 and 9) are left out. There is no reflection.
- Cut-outs (alpha tests) are drawn solid, and a face that takes the colour of its wall takes the colour of its material.
- Textures are reduced to their average colour, also those of a glTF scene, and a frame holds at most 16777215 triangles. Paint details as separate materials, like the face in `src/kite.cpp`.
- No motion blur. `--shutter`, `--spp` and the filters belong to the other paths, and the program says so.
- Two borders closer than about two pixels merge. Draw thin things with `fine`.
- With `--input` a held drawing uses the mesh of its first frame. A stream that starts in the middle of a drawing holds from where it starts.
- The path needs OpenGL 4.5 with three storage blocks in the vertex stage. `forge check` links every shader.
