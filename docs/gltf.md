# glTF scenes

Forge reads glTF 2.0, as `.glb` or as `.gltf` with its files next to it, with animation. From Blender it is easier with [the add-on](blender.md).

```sh
./forge render --gltf examples/lure.glb --camera Wide --path film --fps 24 --start 20 --width 1920 --height 1080 --out lure.png
./forge film examples/lure.json --out lure.mp4
python tools/film.py ./forge close.mp4 --gltf examples/lure.glb --camera Close --path film --frames 60 --start 82
```

`--camera` and `--clip` choose by name. Without them Forge looks through the first camera and plays all animations together. A name that is not there ends with the list of those that are. `--ev 1` makes the picture one stop brighter. In a [movie project](agent.md#shot-controls) the file is the `scene` of a shot, with `camera` and `clip` as fields. A shot without a length lasts as long as the animation.

What the picture will lack is printed as lines that begin with `Note:`. In a movie the notes are in the answer, in `notes`.

## What is read

| Part | What Forge takes |
|---|---|
| Geometry | Triangles, strips and fans, indexed or not. Sparse and normalized accessors. Meshes without normals get flat faces. |
| Motion | Translation, rotation and scale with linear, step and cubic keys. Skins with up to eight bones for a vertex. Morph targets. |
| Materials | Base colour, metalness, roughness, emission and normal maps with their factors, `KHR_materials_emissive_strength`, `KHR_materials_unlit`, `KHR_texture_transform`, cut-outs. |
| Pictures | PNG and JPEG, inside the file or next to it. WebP through `EXT_texture_webp`. FFmpeg on PATH reads them. Each is scaled to a square of 128 to 4096 pixels. |
| Lamps | `KHR_lights_punctual`: point, spot and directional, up to 32. |
| Cameras | Perspective. The picture keeps the vertical angle of view. |
| Moving values | `KHR_animation_pointer` for the angle of view and for the strength, colour and cone of a lamp. |

A file without a camera is seen whole from the front. A file without lamps gets three.

## What is not

- Files packed with Draco or meshopt end with an error that says so. Export without compression.
- Glass (`KHR_materials_transmission`) and blending become a thin clear pane, without colour and refraction. A blended picture is cut out at half of the way.
- Clearcoat, sheen, specular tint and the other material extensions are not read.
- Vertex colours give one colour to each triangle.
- Lines, points and `EXT_mesh_gpu_instancing` are not drawn.
- All pictures repeat, and all of a material follow one placement.
- `--path ink` takes the average colour of a picture. [Limits of a drawing](ink.md#limits)

## Units

glTF is in metres with Y up, Forge has Z up. A point `(x, y, z)` becomes `(x, -z, y)`. Strengths of lamps are candela and lux. Forge divides them by 683, which gives the watts Blender started from. A file written by `forge export` keeps the units of Forge.

## More than glTF can say

The add-on writes a few values into `extras`. Any program can do the same. Lengths are in metres.

| Where | Key | Meaning |
|---|---|---|
| Light | `radius` | Size of the lamp for soft shadows. For a directional light the tangent of half the angle it is seen under |
| Spot light | `axisU`, `axisV` | Half sides of a rectangular panel in the axes of its node. The cone is then ignored |
| Camera | `forge.aperture_radius` | Radius of the lens opening. Without it everything is sharp |
| Camera | `forge.focus`, `forge.focus_on`, `forge.focus_keys` | Distance, name of a node to follow, or pairs of a time and a distance |
| Scene | `forge.sky` | `zenith`, `horizon` and `ground` as linear RGB |
| Scene | `forge.mist`, `forge.mist_color` | Density for a metre and colour of the mist |
| Scene | `forge.exposure`, `forge.bloom` | Stops, and strength of the glow |
