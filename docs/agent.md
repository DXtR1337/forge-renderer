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

Send the lines below to `forge agent --root . --max-samples 2000000`. Each gets one line back. A successful edit becomes the current project. A rejected edit leaves the previous version intact.

```jsonl
{"project":{"id":"dial","scene":"meridian","seconds":2,"orbit":[-38,1],"track":"core"}}
{"action":"scout"}
{"action":"preview"}
{"action":"preview","edit":{"light":{"to":0.2,"last":12}}}
{"action":"save"}
```

The second preview reuses any matching frames. `save` writes a new JSON file in the project directory. Reopen it with `{"project":"movie.json"}`. `show` returns the project. `undo` restores the previous successful edit once. A session ends at EOF. The JSON file and frame cache outlive the session.

For MCP clients register the executable with arguments `["mcp","--root","/absolute/project","--max-samples","2000000"]`. Replace the root with a real writable folder. Forge speaks [MCP over stdio](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports). A single tool, `forge_film`, accepts the same JSON objects. Preview calls also return an inline PNG up to 2 MiB. Larger sheets return a file path. Only the local process reads and writes project files. A client may send the preview to its model provider.

The default session covers 2 million new primary camera samples. Set `--max-samples 0` for planning, scouting and reuse of complete renders. A request over budget fails before opening a GL context. Forge reserves the full cost when rendering starts. A driver or codec failure after that point can consume part or all of the reservation. `remaining` reports the balance. The budget counts primary samples only. It cannot predict GPU seconds or charges, as path lengths, compilations and host work vary.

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
| Reset that control | `{"edit":{"id":"dial","light":null}}` |
| Move a shot | `{"order":["halo","dial"]}` |
| Check the draft cost | `{"draft":true}` |
| Make a draft | `{"action":"film","draft":true}` |
| Inspect only the second subject | `{"action":"preview","only":"halo"}` |

`plan` is the default action. It checks metadata and sizes. Actual rendering checks frame payloads as well and recalculates the budget before proceeding. `new` is the number of unique frames to compute, `reuse` includes duplicates, and `ranges` lists missing shot-local intervals with the end excluded. After twelve disjoint runs a trailing `"..."` keeps the reply small. Counts remain exact. `range` selects global film indices. A preview reports `picks` by shot, with the local frame number printed below each panel.

## Shot controls

Project defaults are 1920 × 1080 at 60 fps, 24 samples per pixel and 3 shutter phases. Set `size` to an even width and height in an array. `shutter` accepts odd values from 1 to 9, at most `spp`. `exposure` is a fraction of a frame from 0 to 1, default 0.5. Use multiples of the shutter count for equal weights. A project can contain up to 1024 shots and 216000 frames. A single shot can omit the outer `shots` array when using default project settings.

| Field | Meaning |
| --- | --- |
| `id` | Unique shot name. Defaults to its initial one-based position. Use explicit names when reordering. |
| `scene` | `meridian`, `eclipse`, a project-relative OBJ, a Stage PNG or a .forge stream. |
| `seconds` or `frames` | Length. Defaults to two seconds. Durations round to the nearest frame. |
| `start`, `speed` | Source time in seconds and playback multiplier. Zero speed freezes source motion. Camera tracks still run. |
| `orbit`, `roll` | Degrees around the focus point or around the viewing direction. |
| `zoom`, `focus` | Positive factors. Zoom moves the camera closer. Focus scales the focus distance. |
| `track` | `"core"` on either demo, `"beacon"` in Eclipse or a zero-based lamp index. Re-aim and focus each phase before applying roll and focus. |
| `light`, `lamp` | Power multiplier and optional zero-based lamp selection. Defaults to all analytic lights. Emitting materials keep their radiance. |
| `ev` | Exposure compensation in stops. |
| `ease` | `smooth` by default. Also `linear`, `in` and `out`. |

Animate `orbit`, `roll`, `zoom`, `focus`, `light` or `ev` with a constant, `[from,to]` or `{"from":1,"to":2,"last":12,"ease":"in"}`. The last form can omit `from`, `last` or `ease`. Tail edits begin halfway between the preceding frame and the first edited frame. The camera, focus and lamps are evaluated at every shutter tap.

An OBJ uses the built-in turntable. A Stage PNG uses its central pose frozen in 3D. A .forge stream supplies one pose per frame at the project rate. A single pose is held. When retiming a clip Forge selects the nearest source pose and animates the camera continuously across the shutter. Export a full multi-phase stream to the lower-level `render` command when actor motion needs distinct source poses inside each exposure.

## Keep the expensive work

- `scout` uses the CPU and samples up to 33 views per shot. It tests a central grid of 45 rays against the fixed set out to 55% of focus distance. A warning means at least one third of those rays met foreground geometry. Animated objects, cutouts and glass are excluded. This heuristic can flag intentional framing or miss brief obstructions. If a dolly can clear the sampled views, the report may suggest a zoom multiplier. Review the result.
- `preview` samples up to five frames per shot at up to 320 pixels on the long side. A tail edit puts two samples near the end. Use `--only ID` or `--range A:B` on long timelines. A single sheet supports twelve shots.
- `film --draft` keeps animation timing at up to 512 pixels, 6 spp and three phases. Omit `--draft` for the project quality. Set `--cuda ABSOLUTE_OIDN_LIBRARY` for a separately installed OIDN 2 CUDA backend. The default filter is built into Forge.
- The executable contains its shaders. MP4 encoding needs FFmpeg with libx264 on PATH. `--audio FILE` adds local music on the final mux. Send a trusted local file. `--out NAME.mp4` chooses an unused path. `--cache-only` permits split work without writing a movie. Run `film` on the same project to finish.
- `.forge-cache` holds one record per independent frame. Film records contain intra-only H.264 with a fixed quantizer. That makes joining and splicing cheap and increases file sizes compared with inter-frame delivery codecs. Each bounded encoder batch commits up to 24 frames at a time. Interrupted batches can be rendered again. The preview cache is separate.
- A key includes the renderer build fingerprint, render profile, source identity, local frame clock and evaluated controls for all phases. Reordering or renaming a shot preserves its frames. Camera or light changes invalidate affected frames. The cache is for a trusted project and runtime. It does not isolate different drivers or devices using the same build. Start a fresh cache when changing device, driver, OIDN plugins or FFmpeg build. Keep the same runtime for strict reproducibility.
- Use only trusted asset directories. The stdio tool restricts model-selected assets to project files and does not expose shells, shader overrides, output path overrides or library loading. It does not isolate the process from other system users. It runs one request at a time.
