# The film look

`--path film` finishes a frame the way a camera and a print would. Every step has a number you can change, and `0` turns it off. `cream`, `smear` and `print` are switches: any number above 0 is on.

```sh
./build/forge render --scene keeper --path film --shutter 9 --out keeper.png
./build/forge render --scene keeper --path film --shutter 9 --film smear=0,grain=.5 --out no-streaks.png
./build/forge render --scene keeper --path film --shutter 9 --look classic --out plain.png
```

`--look classic` starts from the plain chain of the path tracer, with every control below off (`haze` and `mist` go back to 1). Controls you name in `--film` still apply on top of it. The other paths (`packed`, `tiles`, `reference`) have none of this.

## Controls

| Key | Default | What it does | What you see without it |
|---|---|---|---|
| `ao` | 1 | Horizon occlusion from the depth of each phase, at a quarter of the resolution. It darkens fill light only, never a lamp. | Objects float: no soft dark where a collar meets a coat. |
| `contact` | 1 | A short shadow march in depth towards the strongest lamp of each pixel. Runs only in scenes that use shadow maps, so not in a scene with glass. | Small gaps of light under things that touch. |
| `air` | .25 | Light scattered by the haze between the lens and the set, with shadows. Multiplies the density of the scene's own fog. Behind the focus it blurs with the lens. | Lamps stop glowing into the room. |
| `haze` | .36 | How much of the old flat fog is left. `1` is the full veil of v0.1.0. | At `1` near blacks turn grey. At `0` distance disappears. |
| `anisotropy` | .45 | How strongly the haze scatters forward, 0 to .9. | At `0` a lamp behind a figure glows no more than one beside it. |
| `reach` | 40 | Longest march through the haze, in scene units, at least 1. | Lower it to save time indoors. |
| `skin` | 1 | Material kind 4: light spreads below the surface by about 3 mm in red and under 1 mm in blue, and a second, tighter highlight sits on the first. Scene units are metres. | Skin looks like painted plaster. |
| `cream` | 1 | Depth of field in four layers: far, sharp, near and a second near one. A blurred thing in front gets a soft edge over a sharp background. | Lamps out of focus break into a few separate discs. |
| `cat` | 1 | A second opening in the lens barrel cuts discs near the edge of the frame. | Discs stay round in the corners. |
| `core` | 1 | A slightly brighter centre in each disc. | Flat discs. |
| `smear` | 1 | Joins the shutter phases of a moving edge into one streak, along its own motion. | Rain and sparks become rows of dots. |
| `print` | 1 | Tone curve with a true black and a long shoulder, then a cool to warm split that leaves skin alone. | The brighter, flatter curve of v0.1.0. `halation`, `flare`, `grain`, `vignette` and `aberration` belong to the print and go with it. |
| `halation` | 1 | Red-orange glow around real highlights. | Lamps end in a clean edge. |
| `flare` | 1 | Horizontal blue streak from very bright sources. | No streak. |
| `grain` | 1 | Grain in density: most in the mid-tones, new in every frame, two pixels wide at UHD. | Clean gradients, and some banding in 8 bits. |
| `mist` | .5 | Screen glow of round lamps in fog. `1` is v0.1.0. | Smaller halos. |
| `vignette` | 1 | Falloff towards the corners. | Even corners. |
| `aberration` | 1 | Red and blue drift apart towards the corners. | Sharp corners. |

Values go from 0 to 100. Above 1 most effects get stronger than a real lens would show.

## What each one costs

<!-- control-table -->
| Without | GPU time saved, Keeper | GPU time saved, Chronometer |
|---|---:|---:|
| `ao` | +30.4 ms | +46.0 ms |
| `contact` | not used | +17.0 ms |
| `air` | +72.9 ms | +5.6 ms |
| `skin` | +1.1 ms | not used |
| `cream` | +38.7 ms | +31.8 ms |
| `smear` | +22.9 ms | +18.4 ms |
| `lamp tolerance` | -387.5 ms | +1.6 ms |
<!-- /control-table -->

At 3840 × 2160 with nine phases. `python benchmarks/film_look.py measure ./build/forge` fills it in. `lamp tolerance` compares the default with `--strict-reuse`, so its number is negative when the tolerance saves time.

## What the path needs

- `--shutter` takes odd counts up to 15. Streaks need at least 3. A phase moves an edge by at most 1.25% of the frame width before gaps come back, so give fast motion more phases rather than more samples.
- `--refit` and `--upload ring` are on for this path. Streaks compare each triangle with its place one phase earlier. With `--upload driver` there is no earlier mesh and `smear` does nothing.
- Lamps that flicker by less than 2% or drift by less than 5% of their radius inside one exposure keep their shadow maps and reflections. `--strict-reuse` compares them exactly.
- Glass keeps two depths. The reflection stays on the pane with its own blur, and what is behind the pane blurs by its own distance.
- Material kind 9 adds light and hides nothing: a beam, breath on a window, a glow.
- `--pipe-p010` sends the print as 10-bit BT.709 video. It never passes through 8 bits.

## Limits

- One thing per layer and pixel. Two surfaces at very different distances, both far out of focus and side by side, can leave a faint edge.
- A near blur is capped at 4.5% of the frame width.
- Skin blur works on what the camera sees. It does not carry light through an ear.
- A small fast thing between the plane of focus and twice its distance can break into separate copies when the set behind it is much further away. The Keeper keeps its rain out of that range.
- What moves behind a pane keeps its separate copies. The motion comes from the first surface, and that is the glass.
- A drop just outside the plane of focus shows one lens position per phase, so its streak can wobble by a pixel. Raise `--shutter`.
- Light below the skin and the four layers belong to the built-in filter. `--filter oidn`, `cuda` and `shared` get the plain lens and hard skin, `--filter off` loses the skin. The program says so.
- The film path is not a reference. It caches diffuse light in a coarse field. Use `packed` when the light itself has to be right.
