# Forge 0.2.0

The film path. v0.1.0 traced every ray and stopped there. This version adds a second way to make a frame, meant for moving pictures, and the lens, the air and the print that go on top of it.

![The Keeper, plain on the left and finished on the right](images/keeper-look.jpg)

```sh
./build/forge render --scene keeper --path film --shutter 9 --width 1920 --height 1080 --out keeper.png
```

## New

- **`--path film`.** Visibility comes from the rasterizer, once per shutter phase. Slow diffuse light is cached, shadows come from depth maps or from rays where a scene has glass, and reflections are reused inside an exposure while they still match. `hybrid`, `hybrid-a`, `hybrid-b` and `probe` are the same path with parts switched off, for comparison.
- **Continuous streaks.** Each shutter phase knows how far every pixel moved. Fast bright things leave one streak instead of a row of copies.
- **A lens in four layers.** Things in front of the focus melt over what is sharp. Lamps behind it become discs, cut by the barrel near the corners. Glass keeps two depths: its reflection and the view behind it.
- **Skin.** Light spreads below the surface, further in red than in blue, and a second highlight sits on the first.
- **Light in the air.** Every lamp scatters in the scene's own fog, with shadows. Occlusion and short contact shadows ground small things.
- **A print.** A tone curve with a true black, halation, an anamorphic streak and grain that lives in density.
- **18 controls** for all of that, with `--film KEY=N`. `--look classic` turns the set off. [What each one does](film-look.md)
- **Material kind 9** adds light and hides nothing: a beam, breath on a window.
- **Ten bits.** `--pipe-p010` sends BT.709 P010, next to `--pipe-nv12`. `tools/film.py` encodes it as HEVC Main 10.
- **Two scenes.** `keeper` and `chronometer`.
- **In a film project:** `path`, `fstop`, `macro` to follow a point on a surface, `--nvenc`, `--shared` for denoising without a copy through the CPU, and `--watermark` with your own PNG.

## Faster

- Shadow maps skip clusters of triangles that cannot touch a face. The maps come out the same.
- A lamp that flickers by less than 2% inside one exposure keeps its shadow maps and its reflections. `--strict-reuse` turns this tolerance off.
- The moving tree can be updated across frames with `--motion-window`, and `--pose-ahead` prepares the next pose while the GPU finishes the last one.

The [table of frame times](performance.md#one-frame-on-a-geforce-gtx-1080) and the [cost of each control](film-look.md#what-each-one-costs) come from `benchmarks/film_look.py`.

## Changed arguments

| Argument | Now | Before |
|---|---|---|
| `--shutter` | odd, 1 to 15 | odd, 1 to 9 |
| `--path` | also `film`, `hybrid`, `hybrid-a`, `hybrid-b`, `probe` | `packed`, `tiles`, `reference` |
| `--upload` | `ring` by default on the film path | `driver` everywhere |
| `--refit` | always on for the film path | off unless asked for |
| `--filter` | also `shared` | `guided`, `off`, `oidn`, `cuda` |

The default path is still `packed`. On the machine used for development, `packed`, `tiles` and `reference` gave the same bytes as v0.1.0 for Eclipse, and `packed` did for the sample OBJ. In Meridian the filter rounds one pixel of 518,400 differently, by one step. With `--filter off` it is the same there too. `--negative` still takes at most nine phases and needs one of these three paths.

## Not there yet

- The film path is not a reference. Diffuse light sits in a coarse field, and any change of a lamp bakes it again, even a flicker.
- Controls of the look are command line options. A film project cannot set them per shot.
- Contact shadows need shadow maps, so scenes with glass go without.
- Skin blur is a screen effect. Light does not come through an ear.
- With an external denoiser (`--filter oidn`, `cuda` or `shared`) the film path has no skin blur and uses the plain lens.
- A small fast thing just behind the focus can still break into copies when the set behind it is far away. So can anything fast behind glass.
- Above nine samples the discs of the lens can show slight corners. Nine phases with one sample each give the roundest ones.
- The film path needs eight compute image units. `forge info` prints the number. Try `--path hybrid-b` on a driver with fewer.
- Tested by hand on Windows with one NVIDIA card. Linux has only the CI, which builds it and runs the tests on Mesa.
