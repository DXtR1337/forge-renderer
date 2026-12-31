# SPDX-License-Identifier: MIT
"""The Blender scene as a GLB that Forge reads.

Blender's own exporter writes the meshes, bones, shape keys, materials and their movement. Cameras, lamps and the
world come from here, sampled in every frame: the exporter leaves out area lamps, the size of lamps, the world,
depth of field and exposure. All of it is plain glTF 2.0. What glTF has no place for sits in `extras`.
"""
import json
import math
import struct

import bpy
from mathutils import Matrix

LUMENS = 683  # per watt, as Blender's exporter counts
TURN = Matrix(((1, 0, 0), (0, 0, 1), (0, -1, 0)))  # Z up to Y up
# Modifiers whose result changes with time. glTF carries one state of the mesh.
RESTLESS = {"BUILD", "CLOTH", "DYNAMIC_PAINT", "EXPLODE", "FLUID", "MESH_CACHE", "MESH_SEQUENCE_CACHE", "OCEAN",
            "PARTICLE_INSTANCE", "SOFT_BODY", "SURFACE", "WAVE"}
SOLID = {"MESH", "CURVE", "SURFACE", "FONT"}
QUIET = {"ARMATURE", "CAMERA", "EMPTY", "LATTICE", "LIGHT", "LIGHT_PROBE", "SPEAKER"}


class Scene:
    """What was written: the shots, one per camera, and everything the picture will lack."""

    def __init__(self):
        self.shots, self.notes = [], []

    def note(self, text):
        if text not in self.notes:
            self.notes.append(text)


def rendered(view_layer):
    found = {}

    def walk(layer):
        if layer.exclude or layer.collection.hide_render:
            return
        found.update((o.name_full, o) for o in layer.collection.objects)
        for child in layer.children:
            walk(child)
    walk(view_layer.layer_collection)
    return list(found.values())


def rate(render):
    """Forge counts whole frames in a second."""
    return max(1, round(render.fps / render.fps_base))


# ---- one moment

def lens(camera, depsgraph, render):
    data = camera.data
    width, height = (render.resolution_x * render.pixel_aspect_x, render.resolution_y * render.pixel_aspect_y)
    p = camera.calc_matrix_camera(depsgraph, x=round(width), y=round(height))
    moment = {"tall": 2 * math.atan(1 / p[1][1]), "aspect": p[1][1] / p[0][0], "shift": (p[0][2], p[1][2])}
    dof = data.dof
    if dof.use_dof:
        focus = dof.focus_distance
        if dof.focus_object:
            there = dof.focus_object.evaluated_get(depsgraph).matrix_world.translation
            focus = -(camera.matrix_world.inverted() @ there).z
        moment["focus"] = max(focus, 1e-3)
        moment["aperture"] = data.lens * .0005 / max(dof.aperture_fstop, .01)
    return moment


def emission(lamp):
    """The first Emission node behind the output of a lamp."""
    tree = lamp.node_tree
    if not tree:
        return None
    for output in tree.nodes:
        if output.type == "OUTPUT_LIGHT" and output.is_active_output:
            link = next(iter(output.inputs["Surface"].links), None)
            if link and link.from_node.type == "EMISSION":
                return link.from_node
    return None


def shine(lamp, scale, engine):
    """Colour and strength of a lamp, in the units of KHR_lights_punctual."""
    data = lamp.data
    color, watts = list(data.color), data.energy * 2 ** data.exposure
    if data.use_temperature:
        color = [a * b for a, b in zip(color, data.temperature_color)]
    node = emission(data) if engine == "CYCLES" else None
    if node:
        if not node.inputs["Color"].links:
            color = [a * b for a, b in zip(color, node.inputs["Color"].default_value)]
        if not node.inputs["Strength"].links:
            watts *= node.inputs["Strength"].default_value
    if data.type != "SUN" and not data.normalize:
        watts *= data.area(matrix_world=lamp.matrix_world)
    most = max(color)
    if most > 1:
        color, watts = [c / most for c in color], watts * most
    power = watts * {"SUN": 1, "AREA": 1 / math.pi}.get(data.type, 1 / (4 * math.pi)) * LUMENS
    moment = {"color": color, "power": 0 if lamp.hide_render else power}
    if data.type == "SPOT":
        moment["outer"] = min(data.spot_size / 2, math.pi / 2)
        moment["inner"] = moment["outer"] * (1 - data.spot_blend) * .9999
    return moment


def sample(context, frames, objects, result):
    """Places, lenses and lamps in every frame, and the camera each frame is seen by."""
    scene, moments, cuts = context.scene, {}, []
    lamps = [o for o in objects if o.type == "LIGHT"]
    cameras = {o for o in objects if o.type == "CAMERA"}
    for frame in frames:
        scene.frame_set(frame)
        depsgraph = context.evaluated_depsgraph_get()
        if scene.camera is None:
            raise RuntimeError("The scene has no camera")
        cameras.add(scene.camera)
        cuts.append(scene.camera)
        for o in [*lamps, *sorted(cameras, key=lambda c: c.name)]:
            now = o.evaluated_get(depsgraph)
            place, turn, scale = now.matrix_world.decompose()
            values = (shine(now, scale, scene.render.engine) if o.type == "LIGHT"
                      else lens(now, depsgraph, scene.render) if now.data.type == "PERSP" else None)
            if values is None:
                if o == scene.camera:
                    raise RuntimeError(f"Camera '{o.name}' has no perspective. Forge needs one")
                continue
            values.update(place=TURN @ place, turn=(TURN @ turn.to_matrix()).to_quaternion(), scale=scale,
                          frame=frame)
            moments.setdefault(o, []).append(values)
    for o in {c for c in cuts}:
        if any(abs(s) > 1e-4 for s in moments[o][0]["shift"]):
            result.note(f"Camera '{o.name}' has a shifted lens. Forge looks straight ahead")
    return moments, cuts


# ---- the world

def picture(image):
    """The average light of a panorama straight above, along the horizon and below."""
    import numpy
    width, height = image.size
    if not width or not height:
        return None
    texels = numpy.empty(width * height * image.channels, numpy.float32)
    image.pixels.foreach_get(texels)
    rows = texels.reshape(height, width, image.channels)[:, :, :3].mean(1)  # from below
    if not image.is_float and image.colorspace_settings.name == "sRGB":
        rows = numpy.where(rows <= .04045, rows / 12.92, ((rows + .055) / 1.055) ** 2.4)
    angle = (numpy.arange(height) + .5) / height * math.pi - math.pi / 2
    size = numpy.cos(angle)
    ahead = numpy.abs(angle) < math.radians(20)

    def mean(some):
        share = size * some
        return [float(c) for c in (rows * share[:, None]).sum(0) / share.sum()]
    return {"zenith": mean(angle >= math.radians(20)), "horizon": mean(ahead), "ground": mean(angle <= -math.radians(20))}


def sky(world, result):
    if not world:
        return dict.fromkeys(("zenith", "horizon", "ground"), [0, 0, 0])
    color, strength = list(world.color), 1
    found = mist = None
    output = next((n for n in world.node_tree.nodes if n.type == "OUTPUT_WORLD" and n.is_active_output),
                  None) if world.node_tree else None
    if output:
        link = next(iter(output.inputs["Surface"].links), None)
        node = link.from_node if link else None
        volume = next(iter(output.inputs["Volume"].links), None)
        if volume and volume.from_node.type in {"VOLUME_SCATTER", "PRINCIPLED_VOLUME"} \
                and not volume.from_node.inputs["Density"].links:
            mist = volume.from_node.inputs
        elif volume:
            result.note("The world has a volume that is not even. It is not carried")
        if not node:
            color = [0, 0, 0]
        elif node.type != "BACKGROUND":
            result.note(f"The world is made of a node {node.bl_label}. Its plain colour is used")
        else:
            color = list(node.inputs["Color"].default_value)[:3]
            strength = node.inputs["Strength"].default_value
            source = next(iter(node.inputs["Color"].links), None)
            if source and source.from_node.type == "TEX_ENVIRONMENT" and source.from_node.image:
                found = picture(source.from_node.image)
                result.note("The panorama of the world becomes three colours: above, along the horizon and below. "
                            "Add a lamp for the sun in it")
            elif source:
                result.note(f"The world takes its colour from {source.from_node.bl_label}. "
                            "The plain colour under the link is used")
    found = found or dict.fromkeys(("zenith", "horizon", "ground"), color)
    found = {k: [c * strength for c in v] for k, v in found.items()}
    if mist and mist["Density"].default_value > 0:
        # The sky is seen through the mist, and far things fade into the colour of its horizon.
        found = {k: [a * b for a, b in zip(v, mist["Color"].default_value)] for k, v in found.items()}
        found |= {"mist": mist["Density"].default_value, "mist_color": found["horizon"]}
    return found


# ---- what stays behind

def inspect(context, objects, film, result):
    depsgraph = context.evaluated_depsgraph_get()
    keys = [o for o in objects if o.type == "MESH" and o.data.shape_keys]
    for o in objects:
        where = f"'{o.name}'"
        if o.type not in SOLID | QUIET:
            result.note(f"{where} is a {o.type.lower()} object, which glTF does not carry")
            continue
        for m in o.modifiers:
            if not m.show_render or m.type == "ARMATURE":
                continue
            if keys and o.type == "MESH":
                result.note(f"Modifier {m.name} of {where} is left out, because '{keys[0].name}' has shape keys. "
                            "Apply it to keep it")
            elif film and m.type in RESTLESS:
                result.note(f"Modifier {m.name} of {where} changes with time. It stays as it is in the first frame")
            elif film and m.type == "NODES" and moves(o, m):
                result.note(f"Geometry nodes of {where} change with time. They stay as they are in the first frame")
        if any(p.settings.type == "HAIR" for p in o.particle_systems):
            result.note(f"{where} has particle hair, which glTF does not carry")
        for slot in o.material_slots:
            if slot.material:
                materials(slot.material, result)
    if any(i.is_instance and i.object.type == "LIGHT" for i in depsgraph.object_instances):
        result.note("Lamps inside instances are left out. Make the instances real to keep them")
    return not keys


def moves(o, modifier):
    head = f'modifiers["{modifier.name}"]'
    data = o.animation_data
    curves = [d.data_path for d in data.drivers] if data else []
    if data and data.action:
        for layer in data.action.layers:
            for strip in layer.strips:
                for bag in strip.channelbags:
                    curves += [c.data_path for c in bag.fcurves]
    group = modifier.node_group
    return any(p.startswith(head) for p in curves) or bool(group and any(
        n.type in {"INPUT_SCENE_TIME", "SIMULATION_INPUT"} for n in group.nodes))


def materials(material, result):
    tree = material.node_tree
    if not tree:
        return
    where = f"Material '{material.name}'"
    output = next((n for n in tree.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
    if not output:
        return
    link = next(iter(output.inputs["Surface"].links), None)
    if link and link.from_node.type not in {"BSDF_PRINCIPLED", "EMISSION", "BACKGROUND"}:
        result.note(f"{where} is built around {link.from_node.bl_label}. Only Principled BSDF arrives whole")
    if output.inputs["Displacement"].links:
        result.note(f"{where} has displacement, which is not carried")
    if link and link.from_node.type == "BSDF_PRINCIPLED":
        for name in ("Base Color", "Metallic", "Roughness", "Emission Color"):
            source = next(iter(link.from_node.inputs[name].links), None)
            if source and source.from_node.type.startswith("TEX_") and source.from_node.type != "TEX_IMAGE":
                result.note(f"{where} takes its {name} from {source.from_node.bl_label}. "
                            "glTF knows only pictures and plain values, so bake it first")


# ---- the file

class Glb:
    def __init__(self, path):
        self.path = path
        data = path.read_bytes()
        size, = struct.unpack_from("<I", data, 12)
        self.doc = json.loads(data[20:20 + size])
        self.bin = bytearray(data[28 + size:]) if len(data) > 28 + size else bytearray()

    def add(self, kind, rows):
        self.bin += b"\0" * (-len(self.bin) % 4)
        flat = [x for row in rows for x in row]
        views, accessors = self.doc.setdefault("bufferViews", []), self.doc.setdefault("accessors", [])
        views.append({"buffer": 0, "byteOffset": len(self.bin), "byteLength": 4 * len(flat)})
        self.bin += struct.pack(f"<{len(flat)}f", *flat)
        accessors.append({"bufferView": len(views) - 1, "componentType": 5126, "count": len(rows), "type": kind})
        if kind == "SCALAR":
            accessors[-1].update(min=[min(flat)], max=[max(flat)])
        return len(accessors) - 1

    def use(self, extension):
        used = self.doc.setdefault("extensionsUsed", [])
        if extension not in used:
            used.append(extension)

    def track(self, target, times, rows, kind):
        """A channel of the one animation of the file. Values that never change need none."""
        if all(max(abs(a - b) for a, b in zip(row, rows[0])) < 1e-7 for row in rows):
            return
        animations = self.doc.setdefault("animations", [])
        if not animations:
            animations.append({"name": "Scene", "channels": [], "samplers": []})
        a = animations[0]
        a["samplers"].append({"input": self.add("SCALAR", [(t,) for t in times]), "output": self.add(kind, rows),
                              "interpolation": "LINEAR"})
        if isinstance(target, str):
            self.use("KHR_animation_pointer")
            target = {"path": "pointer", "extensions": {"KHR_animation_pointer": {"pointer": target}}}
        a["channels"].append({"sampler": len(a["samplers"]) - 1, "target": target})

    def node(self, o, moments, times, **more):
        nodes, first = self.doc.setdefault("nodes", []), moments[0]
        nodes.append({"name": o.name, "translation": list(first["place"]),
                      "rotation": [*first["turn"][1:], first["turn"][0]], **more})
        k = len(nodes) - 1
        self.doc["scenes"][self.doc.get("scene", 0)].setdefault("nodes", []).append(k)
        self.track({"node": k, "path": "translation"}, times, [tuple(m["place"]) for m in moments], "VEC3")
        self.track({"node": k, "path": "rotation"}, times,
                   [(*m["turn"][1:], m["turn"][0]) for m in moments], "VEC4")

    def camera(self, o, moments, times):
        cameras, first = self.doc.setdefault("cameras", []), moments[0]
        entry = {"name": o.data.name, "type": "perspective", "perspective": {
            "yfov": first["tall"], "aspectRatio": first["aspect"], "znear": max(o.data.clip_start, 1e-4),
            "zfar": o.data.clip_end}}
        if "focus" in first:
            forge = {"aperture_radius": first["aperture"], "focus": first["focus"]}
            if any(abs(m["focus"] - first["focus"]) > 1e-5 for m in moments):
                forge["focus_keys"] = [[t, m["focus"]] for t, m in zip(times, moments)]
            entry["extras"] = {"forge": forge}
        cameras.append(entry)
        k = len(cameras) - 1
        self.node(o, moments, times, camera=k)
        self.track(f"/cameras/{k}/perspective/yfov", times, [(m["tall"],) for m in moments], "SCALAR")

    def lamp(self, o, moments, times):
        self.use("KHR_lights_punctual")
        lights = self.doc.setdefault("extensions", {}).setdefault("KHR_lights_punctual", {"lights": []})["lights"]
        data, first = o.data, moments[0]
        entry = {"name": o.name, "color": first["color"], "intensity": first["power"],
                 "type": {"SUN": "directional", "POINT": "point"}.get(data.type, "spot")}
        if data.type == "AREA":
            # A panel shines like a spot of half a turn. Forge reads its true sides.
            entry["spot"] = {"innerConeAngle": 0, "outerConeAngle": math.pi / 2}
            wide, tall = data.size, data.size_y if data.shape in {"RECTANGLE", "ELLIPSE"} else data.size
            round_ = math.sqrt(math.pi) / 2 if data.shape in {"DISK", "ELLIPSE"} else 1
            scale = first["scale"]
            entry["extras"] = {"axisU": [max(abs(wide * scale.x), 1e-3) * round_ / 2, 0, 0],
                               "axisV": [0, max(abs(tall * scale.y), 1e-3) * round_ / 2, 0]}
        else:
            entry["extras"] = {"radius": max(math.tan(data.angle / 2), 1e-4) if data.type == "SUN"
                               else max(data.shadow_soft_size, 1e-3)}
        if data.type == "SPOT":
            entry["spot"] = {"innerConeAngle": first["inner"], "outerConeAngle": first["outer"]}
        lights.append(entry)
        k = len(lights) - 1
        self.node(o, moments, times, extensions={"KHR_lights_punctual": {"light": k}})
        where = f"/extensions/KHR_lights_punctual/lights/{k}/"
        self.track(where + "intensity", times, [(m["power"],) for m in moments], "SCALAR")
        self.track(where + "color", times, [tuple(m["color"]) for m in moments], "VEC3")
        if data.type == "SPOT":
            for name in ("inner", "outer"):
                self.track(f"{where}spot/{name}ConeAngle", times, [(m[name],) for m in moments], "SCALAR")

    def save(self):
        self.bin += b"\0" * (-len(self.bin) % 4)
        if self.bin:
            self.doc.setdefault("buffers", [{}])[0]["byteLength"] = len(self.bin)
        text = json.dumps(self.doc, separators=(",", ":")).encode()
        text += b" " * (-len(text) % 4)
        with self.path.open("wb") as file:
            file.write(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(self.bin)))
            file.write(struct.pack("<I4s", len(text), b"JSON") + text)
            file.write(struct.pack("<I4s", len(self.bin), b"BIN\0") + self.bin)


def save(context, path, first, last):
    """Write frames `first` to `last` of the scene. Frame n lies at n / rate(render) seconds."""
    scene, render, result = context.scene, context.scene.render, Scene()
    objects = rendered(context.view_layer)
    was = {"frame": scene.frame_current, "range": (scene.frame_start, scene.frame_end),
           "preview": scene.use_preview_range, "rate": (render.fps, render.fps_base)}
    fps = rate(render)
    try:
        if abs(render.fps / render.fps_base - fps) > 1e-3:
            result.note(f"Forge plays {fps} frames a second instead of {render.fps / render.fps_base:.3f}")
        # The exporter multiplies by the base instead of dividing, so it gets a rate without one.
        render.fps, render.fps_base = fps, 1
        # The shutter opens before the first frame and closes after the last one.
        frames = range(max(first - 1, 0), last + 2)
        scene.use_preview_range = False
        scene.frame_start, scene.frame_end = frames[0], frames[-1]
        moments, cuts = sample(context, frames, objects, result)
        lamps = sum(o.type == "LIGHT" for o in moments)
        if lamps > 32:
            raise RuntimeError(f"The scene has {lamps} lamps. Forge takes 32")
        scene.frame_set(first)
        flat = inspect(context, objects, last > first, result)
        done = bpy.ops.export_scene.gltf(
            filepath=str(path), check_existing=False, export_format="GLB", use_renderable=True, export_apply=flat,
            export_cameras=False, export_lights=False, export_animation_mode="SCENE", export_frame_range=True,
            export_anim_scene_split_object=False, export_influence_nb=8, export_all_vertex_colors=False,
            export_current_frame=True)
        if "FINISHED" not in done:
            raise RuntimeError("Blender could not write the scene")
        glb = Glb(path)
        for o, values in moments.items():
            times = [m["frame"] / fps for m in values]
            (glb.lamp if o.type == "LIGHT" else glb.camera)(o, values, times)
        around = sky(scene.world, result)
        glb.doc["scenes"][glb.doc.get("scene", 0)].setdefault("extras", {})["forge"] = {
            **{k: around.pop(k) for k in ("mist", "mist_color") if k in around},
            "sky": around, "exposure": scene.view_settings.exposure}
        glb.save()
    finally:
        render.fps, render.fps_base = was["rate"]
        scene.frame_start, scene.frame_end = was["range"]
        scene.use_preview_range = was["preview"]
        scene.frame_set(was["frame"])
    # Cameras bound to markers cut the film.
    for frame, camera in zip(frames, cuts):
        if first <= frame <= last:
            if result.shots and result.shots[-1]["camera"] == camera.name:
                result.shots[-1]["frames"] += 1
            else:
                result.shots.append({"camera": camera.name, "start": frame, "frames": 1})
    return result
