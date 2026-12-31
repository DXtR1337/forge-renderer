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

## Things and lamps in the set

A set may be more than paintings. These works stand in the list of a frame, in the order in which they happen, and only a drawn picture shows them.

| `op` | What it brings |
|---|---|
| `bryly` | Bodies: boxes, seats, pipes, people in the last row. Each names a table of triangles that carry their own paint and stroke, and a matrix. They take three calm tones, and with `duch` the set shows through them. |
| `swiatla` | Lamps that light paintings and bodies alike. A lamp has a place, a reach, a colour, sometimes a cone and a box it does not leave. Posts, an opening in a wall or the windows of a passing train can stand in its way. With `ulica` the set is an alley along x: up to the first of these the lamps reach everything, from the second on, and before the third, the paint only takes the colour that follows. |
| `pas` | The edge of low sunlight: a plane through `P`. What lies on the side of `n` takes the factor `jasno`, the rest `ciemno`, with `miek` metres between them, inside of the box `gdzie`. A wet floor shows it. |
| `rozjasnij` | A pool of light: factors `jasno` inside and `ciemno` outside, and `dodaj` is added inside. `ksztalt` is `krag`, a circle on a floor (x, y, radius, softness, highest z), `drzwi`, what falls out of a door along -y (x, y, half its width, how it widens, softness, reach), or `dal`, all that is far (from this share of a metre down, and over how much of it). |
| `naklej.w` | A card painted last, such as a label on a thing somebody holds: it may lie behind the surface below it by `tol` metres and still show. |
| `lampa`, `snop_w`, `blask` | A halo in the mist, a beam, and the glow around bodies that shine. |
| `odbicie` | A floor, or the top of a table, that shows the lit set upside down. A map in `mapy` says where it is wet, a layer says how strong the picture is and how far it is drawn out. Figures are not in it. |
| `niebo` | A finished sky, instead of three colours and clouds. |
| `cienie`, `rzutnik`, `oswietl` | Light on the finished set: the shadow of what stands before a lamp, light through a picture, and a lamp that brightens what is near it. The first two bring a map of what the lamp sees: a silhouette from sharp to soft, and how far away it stands. A `rzutnik` with `na` lights only a floor of that height, such as light through a gap in a curtain. |
| `lustro` | A mirror on a wall. What it shows is a track of its own in the same shot, `tor` and `klatka`: a camera behind the glass, and the set, the light and the figures as they are seen from there. Forge draws that picture first, with its strokes, eyes and lips, and hangs it on the glass the other way round, through the map `maska` in the box `B` around the point `P`. What stands before the glass stays before it. With `szyba` it is a window instead: only the figures of that track show in it, over what lies behind the glass, and `szyba` from 0 to 1 is how much of that they hide. A mirror in a mirror, or a figure out of focus in one, has no picture. |
| `nakladka` | Paint over the finished frame, as tiles that add and multiply, or a plain picture with its cover, such as rain. With `tyl` it lies behind the figures. |
| `szyba` | A pane of glass in the set. The record says where its drops, trails, breath and fingers are; Forge paints the mist and the small world upside down in each drop. A scratch comes as a map (`rysa`) over the part `rysa_gdzie` of the frame: how much glass is ground, its dark edge and its glint. What stands before the glass stays clean. |

A painting may be cut into parts (`C`), each as fine as the camera needs it. A large wall then takes little memory, although one end of it stands close.

## A film through a pipe

A shot does not have to touch the disk. `--record -` reads pieces of shots one after the other, and the program that records can still work on the next ones:

```sh
python engine.py | ./build/forge render --record - --home SET --path ink --frames 3365 --width 1920 --height 1080 --pipe-p010 --out - | ffmpeg -f rawvideo -pix_fmt p010le -s 1920x1080 -r 24 -i - film.mkv
```

A piece is `FRP1`, the length of its JSON (u32), the length of its block (u64), the JSON, zeros up to a multiple of 16, and the block. It holds what a file would hold for its frames. `--home` names the folder with `aktorzy/` and `plotna/`. There a painting has its extent in a file of its own, `plotna/ID.json`, because it is often painted while the film is already running. Bodies and maps of floors come once and stay.

`--lean` prepares fewer frames ahead and lets go of paintings that no frame shows, in about half the memory. The end of a render says how much the graphics card held at most.

## What Forge does not know

Strokes and patches of tone are dropped below a smallest size, `min_kreska` and `wyspa`. A shape near that size blinks: it passes in one drawing and fails in the next. `spokoj: 1` in a scene makes a shot steady. What is there leaves at 0.6 of the limit, what is not comes at 1.4 of it, and both take three drawings; a patch grows and shrinks instead of appearing. The noise of the pen no longer takes a stroke down to nothing either: `kreska_min`, a share of its width, is then at least 0.55. Without `spokoj` every frame decides for itself and `kreska_min` works alone.

A steady shot remembers its last drawing, so its frames have to come in order, from any number of pieces. Pieces of up to sixteen shots may take turns, three with `--lean`. If a render starts in the middle of a shot, a shape between the two limits may be there or not, unlike in the whole shot: give every computer whole shots.

A record may ask for something Forge does not know. It then stops and lists the names. `--partial` draws the rest and prints the same list. `--unknown` only prints it, one name in a line after the number of the piece, and draws nothing. That is quick enough to ask before a long render.

## Limits

- Cast shadows between figures use one light. A figure with a light of its own takes none.
- Paint that the recording engine adds by rules of its own is in the picture only if the record or its `.widoki` file stores it: `widoki`, the paint as single cameras saw it, or numbers under `malarz`. `widoki` are drawn, not traced. Next to such a view, `oczy` are places on the head that glow and `rumien` places that blush: x, y, z, a radius and a strength. The glow comes out only where the camera sees the eye or paint named in `swieci`; a blush keeps to the skin.
- Not read yet: sunlit halves of a figure (`drugie`) and storms. Drawn, small patches of paint (`uprosc`) stay.
- A camera has 15 numbers. The last two move the picture to the right and up, in heights of it. Only a drawing can have such a frame.
- The traced set stands as it does in the middle of the shot.
- The pictures of a face are kept in memory: trace long shots in parts. A set of fifty large paintings takes about 1.3 GB on the card. A piece of a stream chooses the size of a painting for its own frames, so its pixels may differ by one step in 255 from those of the whole shot.
- A painting that FFmpeg cannot decode stops the render, which names it. FFmpeg 8.0 refuses some WebP files with transparency; save those as PNG.
