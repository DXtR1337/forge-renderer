# Forge in Blender

One button writes the scene as glTF, starts Forge and shows the picture. A second one makes the film.

![An anglerfish hunts under water, lit in the first shot and drawn in the second](images/lure.webp)

*The Lure*, built in Blender by [one script](../examples/blender_scene.py) and rendered by Forge from [one GLB file](../examples/lure.glb): an armature, shape keys, two cameras and lamps of four kinds. The first shot is lit, the second is drawn. [The film as JSON](../examples/lure.json)

## Install

You need Blender 5.2 or newer, a build of Forge from the current source and, for films and image textures, FFmpeg on PATH. Pack the add-on from the folder of the repository:

```sh
blender --command extension build --source-dir tools/blender
blender --command extension install-file -r user_default -e forge_render-0.1.0.zip
```

Instead of the second line you can choose *Install from Disk* in Edit > Preferences > Get Extensions. Then open Edit > Preferences > Add-ons > Forge Render and set the path of `forge`. Without a path the add-on takes the program on PATH.

## Render

Open the sidebar of the 3D view with N and choose the tab *Forge*. The same panel sits in the render properties.

| Look | Path | What it takes from Blender |
|---|---|---|
| Film | `film` | Motion blur, if it is on for the scene |
| Traced | `packed` | Motion blur and the number of paths per pixel in the panel |
| Drawn | `ink` | Neither. A drawing has one sample and no blur |

*Render picture* takes the current frame, *Render film* the frame range of the scene. Size, percentage, frame rate, shutter and exposure come from the scene. Cameras bound to markers cut the film. The window stays usable while Forge works, and *Stop* ends it. Frames that were finished are used again the next time.

Everything lands in a folder `forge` next to the blend file: the GLB, the pictures, the films and `NAME.json`. That file is an ordinary [movie project](agent.md#shot-controls). Edit it to give one shot another look, a zoom or a different light, then run `forge film NAME.json` in that folder. The next film from Blender writes it anew. An unsaved scene goes to a folder `forge` in the temporary folder of the system.

Without a window:

```sh
blender --background scene.blend --python-expr "import bpy; bpy.ops.forge.render(film=True)"
```

## Build the example

```sh
blender --background --python examples/blender_scene.py -- lure.blend
```

Open `lure.blend` and press the button.

## What arrives and what does not

Meshes, curves and text, armatures, shape keys, modifiers, instances, cameras with depth of field, lamps and Principled BSDF materials arrive. After every render the panel lists what the picture lacks, each with the name of the object. These are the limits of this version:

- A material needs a Principled BSDF with plain values or image textures. Bake noise, gradients and mixes first.
- glTF keeps the topology fixed. A modifier that rebuilds the mesh over time, a cloth, a fluid or geometry nodes with motion stays as it is in the first frame.
- A mesh with shape keys keeps its armature and loses its other modifiers. Apply them first.
- Hair, metaballs, volumes, grease pencil and point clouds are left out. Even mist from a Volume Scatter in the world is carried.
- The world becomes three colours: above, along the horizon and below. A panorama is averaged into them and casts no sharp shadow.
- Glass becomes a thin clear pane.
- Forge takes 32 lamps, a perspective camera and a whole number of frames a second.
- Lamps keep their power in watts and their size. Forge follows fewer bounces of light than Cycles and has its own film curve, so expect a close picture and not the same one.

What a GLB from another program can hold: [glTF scenes](gltf.md).
