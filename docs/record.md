# Recorded shots

`--record SHOT.json` reads one shot of a drawn scene that another program recorded: who stands where, in which pose, in which light, and what the picture does afterwards. The same file goes to `--path ink`, which draws it, and to `--path packed` or `film`, which light it.

```sh
python examples/record.py night
./build/forge render --record night/ujecia/lamplighter.json --path ink --start 40 --width 1920 --height 1080 --out drawn.png
./build/forge render --record night/ujecia/lamplighter.json --path packed --spp 64 --start 40 --width 1920 --height 1080 --out traced.png
```

`--start` is a frame of the shot, 24 to the second. `--track h` or `v` picks the wide or the upright camera. FFmpeg decodes the pictures inside a record, so it has to be on the `PATH`.

A record is a folder. Its keys are Polish, because the engine that writes it is. Every JSON file has a `.bin` next to it, and its `spis` says where an array starts, of which type and shape. Metres, Z up, matrices row after row.

| File | Holds |
|---|---|
| `aktorzy/A.json` | A figure at rest: mesh, four bones to a vertex, 64 fields of colour, the strength of the stroke between any two of them. |
| `aktorzy/A-GROUP.baza.json` | Shapes on top of the bones, shared by a group of shots. |
| `ujecia/SHOT.json` | `tory` (tracks) point to a moment, a place, a light and a list of works for every frame, and hold the camera. |
| `ujecia/SHOT.widoki` | Optional: paint for single frames, added after the shot was recorded. It names the recording it belongs to by its SHA-256 and is refused next to any other. Where it names a field, it holds the finished drawing, strokes included. |
| `plotna/`, `plotna.json` | Paintings of the set, WebP or PNG, and their extent in metres. |

A vertex is `rest + mean + sum(factor[zone][i] * shape[i])`, moved by its bones. The face is a map around a cylinder: field, change of tone, stroke.

**Drawn**, a record keeps the colours, tones and strokes it came with. The map of the face, the strokes on the hands, the glow of the eyes, the cards of the set, the sky, the moon and the lamps in the mist are drawn as recorded. So are the pressure of the pen and the grain of the film: a record keeps their seeds, and Forge draws the same numbers from them as NumPy. **Traced**, colours become materials, the key, the rim and the shade become lamps, the face becomes a texture, and the cards shine with their own paint, so the palette holds. Where a face folds inwards, as at the back of closed lips, it takes the light of a smooth head.

A frame does not depend on where a render starts or how long it is, so several computers can share a shot. What is decided once, such as the size of a texture or the traced set, is decided from the whole shot.

A record may ask for something Forge does not know. It then stops and lists the names. `--partial` draws the rest and prints the same list.

## Limits

- Cast shadows between figures use one light. A figure with a light of its own takes none.
- Paint that the recording engine adds by rules of its own is in the picture only if the record or its `.widoki` file stores it: `widoki`, the paint as single cameras saw it, or numbers under `malarz`. `widoki` are drawn, not traced.
- Not read yet: sunlit halves of a figure (`drugie`), reflections on wet floors, glass and storms. Drawn, small patches of paint (`uprosc`) stay.
- The traced set stands as it does in the middle of the shot.
- The pictures of a face are kept in memory: trace long shots in parts. A set of fifty large paintings takes about 1.3 GB on the card.
- A painting that FFmpeg cannot decode stops the render, which names it. FFmpeg 8.0 refuses some WebP files with transparency; save those as PNG.
