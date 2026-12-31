# Film direction with an agent

Use one executable. A shot is one JSON object. Start on CPU, inspect a few numbered frames, then decide how much GPU work to buy.

```sh
./forge film --example > shot.json
./forge plan shot.json
./forge scout shot.json
./forge preview shot.json
./forge film shot.json --draft
```

The commands accept a filename, inline JSON, or `-` on stdin. The last line on stdout is the only result, a compact JSON object. Diagnostics use stderr. Windows PowerShell users can write UTF-8 directly with `./forge.exe film --example | Set-Content -Encoding utf8 shot.json`.

## Keep a session open

Send the lines below to `forge agent --root . --max-samples 2000000`. Each gets one line back. Run `forge agent --schema` to get the same tool description as an MCP client. A successful edit becomes the current project. A rejected edit leaves the previous version intact.

```jsonl
{"project":{"id":"dial","scene":"meridian","seconds":2,"orbit":[-38,1],"track":"core"}}
{"action":"scout"}
{"action":"preview"}
{"action":"preview","edit":{"light":{"to":0.2,"last":12}}}
{"action":"save"}
```

The second preview reuses any matching frames. `save` writes a new JSON file in the project directory. Reopen it with `{"project":"movie.json"}`. `show` returns the project. `undo` restores the previous successful edit once. A session ends at EOF. The JSON file and frame cache outlive the session.

For MCP clients register the executable with arguments `["mcp","--root","/absolute/project","--max-samples","2000000"]`. Replace the root with a real writable folder. Forge speaks [MCP over stdio](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports). A single tool, `forge_film`, accepts the same JSON objects. Preview calls also return an inline PNG up to 2 MiB. A larger sheet is sent scaled down, and the file it names keeps the full size. Only the local process reads and writes project files. A client may send the preview to its model provider.

The default session covers 2 million new primary camera samples. Set `--max-samples 0` for planning, scouting and reuse of complete renders. A request over budget fails before opening a GL context. Forge reserves the full cost when rendering starts. A driver or codec failure after that point can consume part or all of the reservation. `remaining` reports the balance. The budget counts primary samples only. It cannot predict GPU seconds or charges, as path lengths, compilations and host work vary.

## Choose one of six cameras

[Open the actual sheet](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Choices.png) or send these three lines to a fresh session.

```jsonl
{"project":{"id":"dial","frames":120,"start":1.73,"orbit":[-38,1],"zoom":[1.1,1.66],"roll":[-13,5],"track":"core","scene":"meridian"}}
{"try":[{},{"at":[0.34,0.42],"zoom":1.9,"roll":-14},{"at":[0.70,0.47],"roll":19,"orbit":-66},{"orbit":60,"zoom":0.85,"ev":0.45},{"orbit":137,"zoom":1.18,"roll":-6},{"zoom":2.38,"at":[0.52,0.62]}],"frame":60}
{"pick":2,"action":"save"}
```

`try` takes 2–6 shot patches. Use `only` to identify a shot in a sequence. `frame` is local to that shot. Omit it for a midpoint common to the alternatives. An empty patch shows the current framing. This sheet costs at most 1,036,800 primary samples. Read the one-based labels and send `pick` to commit a choice. A new edit or undo clears the list. A new `try` replaces it.

## Solve a light change

Place the [Meridian negative](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian.fneg) in your project folder. Use a CPU session with `--max-samples 0`. These requests are independent of any loaded movie.

```jsonl
{"meter":{"file":"Meridian.fneg","box":[400,200,64,64],"ev":0.4}}
{"meter":{"file":"Meridian.fneg","box":[400,200,64,64],"protect":[[423,429,113,33],[662,235,34,34],[466,239,28,28]],"ev":0.4,"save":true}}
```

The first request targets a dial. The second keeps the mount, pivot and glowing centre within ±0.05 stops. The [saved grade](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Grade.json) opens in [Darkroom](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Darkroom.html) and develops against the original data.

```sh
python tools/negative.py Meridian.fneg --recipe grade.json --out result.pfm
```

- Rectangles are `[left,top,width,height]` in full-resolution pixels. Omit `box` to meter the whole plate. A box selects a measurement area. **The lamp change applies across the image.**
- The meter uses mean linear Rec.709 luminance before the film curve, bloom and per-channel clipping. Set `step` to an integer shutter offset (centre 0, earlier negative, later positive), or omit for the full exposure. A grade with `step` selects that single phase across the image.
- Give explicit `a` or `b` gains in [0,128] to predict a result. Alternatively `ev` in [−16,16] finds the closest gains to (1,1) by squared distance, restricted to [0,16]. You can protect 1–8 additional rectangles with `tolerance` in stops. `held_ev` follows their order and `range_ev` gives the feasible interval (null lower bound for black).
- If the target cannot be reached, `reachable:false` reports the closest exposure and skips the save. `save:true` writes a new grade without overwriting existing files. Darkroom accepts up to 32× per lamp and 1024× after normalizing a selected phase. Saving reads the entire file once more for its source digest. The `bytes` field counts logical reads, including repeated regions. A measurement without saving reads just the requested plane regions and metadata.
- See [how this was checked](film-tests.md#cost-of-directing-a-shot). A different camera, actual change of lamp position or new occluder needs fresh scene geometry and lighting.

## Build a sequence

The included [four-second film](../examples/film.json) locks onto a luminous sphere, then cuts to a disk at the same screen position. A minimal two-shot project looks like this.

```json
{"fps":60,"shots":[
  {"id":"dial","seconds":2,"scene":"meridian","track":"core","zoom":[1,2]},
  {"id":"halo","seconds":2,"scene":"eclipse","track":"core","zoom":[1.6,1]}
]}
```

A session can now send only the delta.

| Intent | Request |
| --- | --- |
| Review only the cut | `{"action":"preview","range":[114,126]}` |
| Turn down the light at the end | `{"edit":{"id":"dial","light":{"to":0.2,"last":12}}}` |
| Compare a change in one image | `{"action":"compare","edit":{"id":"dial","zoom":1.4}}` |
| Insert a reverse replay at the end | `{"add":{"id":"echo","from":"dial","trim":[108,120],"reverse":true}}` |
| Remove a replay | `{"drop":"echo"}` |
| Reset that control | `{"edit":{"id":"dial","light":null}}` |
| Move a shot | `{"order":["halo","dial"]}` |
| Check the draft cost | `{"draft":true}` |
| Make a draft | `{"action":"film","draft":true}` |
| Inspect only the second subject | `{"action":"preview","only":"halo"}` |

To make several changes at once, send `{"batch":[{"add":{"id":"echo","from":"dial","trim":[108,120],"reverse":true}},{"order":["dial","echo","halo"]}],"action":"save"}`. One batch accepts 1–32 edit, add, drop or order operations. It validates the result and stores one undo point. `compare` takes a single edit and commits on success. Its [two rows](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Compare.png) show original and edited frames chosen from the changed part of the shot.

`plan` is the default action. It checks metadata and sizes. Actual rendering checks frame payloads as well and recalculates the budget before proceeding. `new` is the number of unique frames to compute, `reuse` includes duplicates, and `ranges` lists missing shot-local intervals with the end excluded. After twelve disjoint runs a trailing `"..."` keeps the reply small. Counts remain exact. `range` selects global film indices. A preview reports `picks` by shot, with the local frame number printed below each panel.

## Shot controls

Project defaults are 1920 × 1080 at 60 fps, 24 samples per pixel and 3 shutter phases. A shot on the film path takes one sample per phase unless you set `spp`. A drawn shot has neither samples nor phases to set and counts as four samples per pixel in the budget. Set `size` to an even width and height in an array. `shutter` accepts odd values from 1 to 15, at most `spp`. `exposure` is a fraction of a frame from 0 to 1, default 0.5. Use multiples of the shutter count for equal weights. A project can contain up to 1024 shots and 216000 frames. A single shot can omit the outer `shots` array when using default project settings.

| Field | Meaning |
| --- | --- |
| `id` | Unique shot name. Defaults to its initial one-based position. Use explicit names when reordering. |
| `scene` | `keeper`, `kite`, `chronometer`, `meridian`, `eclipse`, a project-relative OBJ, [glTF or GLB](gltf.md), a Stage PNG or a .forge stream. |
| `camera`, `clip` | Only for glTF: the camera to look through and the single animation to play, by name. Without them the first camera and all animations. |
| `path` | `packed` traces every ray and is the default. `film` is made for motion and applies the [film look](film-look.md). `hybrid` keeps traced soft shadows. `ink` [draws the shot](ink.md#in-a-movie). Set it for the project or for one shot. |
| `ink`, `ink_style` | Only for path `ink`: the controls of `--ink` as an object, such as `{"line":1.4,"hold":3}`, and a palette file inside the project. Set for the project, they are the start for every drawn shot. |
| `seconds` or `frames` | Length. Defaults to two seconds, for glTF to the length of its animation. Durations round to the nearest frame. |
| `start`, `speed` | Source time in seconds and playback multiplier. Zero speed freezes source motion. Camera tracks still run. |
| `orbit`, `roll` | Degrees around the focus point or around the viewing direction. |
| `zoom`, `focus` | Positive factors. Zoom moves the camera closer. Focus scales the focus distance. |
| `track` | `"core"` in Meridian, Chronometer and Eclipse, `"beacon"` in Eclipse, a zero-based lamp index or a fixed world point `[X,Y,Z]`. |
| `at` | Place the tracked point at normalized `[x,y]` from the top left. Use two pairs or `{"to":[0.67,0.33],"last":12}` for animated placement. `scout` reports `aim_px` on the pinhole projection. Check occlusion separately. |
| `trim`, `reverse` | Select a half-open local frame interval `[start,end]` from the original shot or play it backward. Both preserve the original frame clock and cache. |
| `light`, `lamp` | Power multiplier and optional zero-based lamp selection. Defaults to all analytic lights. Emitting materials keep their radiance. |
| `ev` | Exposure compensation in stops. Not for a drawn shot. |
| `fstop` | f-number of the lens, .25 to 128. Leave it out to keep the aperture of the scene. Not for a drawn shot. |
| `macro` | `[x,y,scale,frame]` picks the surface under a point of the original frame and follows it. Scale defaults to 3, frame to 0. Use it instead of `track`. `scout` reports when something hides the point. |
| `ease` | `smooth` by default. Also `linear`, `in` and `out`. |

Animate `orbit`, `roll`, `zoom`, `focus`, `fstop`, `light` or `ev` with a constant, `[from,to]` or `{"from":1,"to":2,"last":12,"ease":"in"}`. The last form can omit `from`, `last` or `ease`. Tail edits begin halfway between the preceding frame and the first edited frame. The camera, focus and lamps are evaluated at every shutter tap.

An OBJ uses the built-in turntable. A glTF scene plays its own animation at any speed, with a pose for every shutter tap. A Stage PNG uses its central pose frozen in 3D. A .forge stream supplies one pose per frame at the project rate. A single pose is held. When retiming a clip Forge selects the nearest source pose and animates the camera continuously across the shutter. Export a full multi-phase stream to the lower-level `render` command when actor motion needs distinct source poses inside each exposure.

## Keep the expensive work

- `scout` uses the CPU and samples up to 33 views per shot. It tests a central grid of 45 rays against the fixed set out to 55% of focus distance. A warning means at least one third of those rays met foreground geometry. Animated objects, cutouts and glass are excluded. This heuristic can flag intentional framing or miss brief obstructions. If a dolly can clear the sampled views, the report may suggest a zoom multiplier. Review the result.
- `preview` samples up to five frames per shot at up to 320 pixels on the long side. A tail edit puts two samples near the end. Use `--only ID` or `--range A:B` on long timelines. A single sheet supports twelve shots.
- `film --draft` keeps animation timing at up to 512 pixels, 6 spp and three phases. Omit `--draft` for the project quality. Set `--cuda ABSOLUTE_OIDN_LIBRARY` for a separately installed OIDN 2 CUDA backend, or `--shared` with the same file to keep the frame on the card. The default filter is built into Forge.
- The executable contains its shaders. MP4 encoding needs FFmpeg with libx264 on PATH. `--nvenc` encodes on an NVIDIA card instead. `--watermark FILE.png --corner tl|tr|bl|br` puts your own mark on the encoded frames and leaves previews clean. `--audio FILE` adds local music on the final mux. A selected excerpt starts at its timeline offset. Use trusted audio files. `--out NAME.mp4` chooses an unused path. `--cache-only` permits split work without writing a movie. Run `film` on the same project to finish.
- `.forge-cache` holds one record per independent frame. Film records contain intra-only H.264 with a fixed quantizer. That makes joining and splicing cheap and increases file sizes compared with inter-frame delivery codecs. Each bounded encoder batch commits up to 24 frames at a time, or 96 with `--nvenc`. Interrupted batches can be rendered again. The preview cache is separate.
- A key includes the renderer build fingerprint, render profile, source identity, local frame clock and evaluated controls for all phases. Reordering or renaming a shot preserves its frames. Camera or light changes invalidate affected frames. The cache is for a trusted project and runtime. It does not isolate different drivers or devices using the same build. Start a fresh cache when changing device, driver, OIDN plugins or FFmpeg build. Keep the same runtime for strict reproducibility.
- Use only trusted asset directories. The stdio tool restricts model-selected assets to project files and does not expose shells, shader overrides, output path overrides or library loading. It does not isolate the process from other system users. It runs one request at a time.
