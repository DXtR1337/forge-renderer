# SPDX-License-Identifier: MIT
"""Forge in Blender: one button for a picture, one for the film. See docs/blender.md."""
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

import bpy
from bpy.props import BoolProperty, EnumProperty, IntProperty, PointerProperty, StringProperty

from . import scene as writer

LOOKS = (
    ("film", "Film", "Rasterised motion, traced shadows and the film look. Fast, for animation"),
    ("packed", "Traced", "Every ray is traced. Slower, with light that bounces"),
    ("ink", "Drawn", "Outlines and flat tones, like an animated film"),
)
PICTURE = "Forge"
job = None  # the render under way
last = {"text": "", "error": False, "notes": [], "file": ""}


def program(context):
    """The Forge program of the preferences, or the one on PATH."""
    addon = context.preferences.addons.get(__package__)
    chosen = bpy.path.abspath(addon.preferences.program) if addon and addon.preferences.program else ""
    found = chosen or shutil.which("forge") or ""
    if chosen and not os.path.isfile(chosen):
        raise RuntimeError(f"There is no program at {chosen}. Set the path in the preferences of the add-on")
    if not found:
        raise RuntimeError("Set the path of the Forge program in the preferences of the add-on")
    return str(pathlib.Path(found).resolve())


def folder():
    """`forge` next to the blend file. An unsaved scene goes to the temporary folder."""
    home = pathlib.Path(bpy.path.abspath("//")) if bpy.data.filepath else pathlib.Path(tempfile.gettempdir())
    home = home / "forge"
    home.mkdir(exist_ok=True)
    return home


def stem():
    name = pathlib.Path(bpy.data.filepath).stem if bpy.data.filepath else "untitled"
    return re.sub(r'[\\/:*?"<>|]', "_", name)


class Job:
    """Forge at work in a process of its own."""

    def __init__(self, context, film):
        scene, look, render = context.scene, context.scene.forge, context.scene.render
        self.home, self.film, self.began = folder(), film, time.time()
        self.program, self.process, self.log = program(context), None, None
        first, end = (scene.frame_start, scene.frame_end) if film else (scene.frame_current,) * 2
        if first < 0:
            raise RuntimeError("Forge counts frames from zero. Move the animation to the right")
        width = max(32, round(render.resolution_x * render.resolution_percentage / 100))
        height = max(32, round(render.resolution_y * render.resolution_percentage / 100))
        file = self.home / f"{stem()}.glb"
        written = writer.save(context, file, first, end)
        self.notes, self.total = written.notes, end - first + 1
        fps, blur = writer.rate(render), render.use_motion_blur and look.path != "ink"
        shutter = 5 if blur else 1
        spp = max(look.samples, shutter) if look.path == "packed" else 5
        exposure = min(render.motion_blur_shutter, 1) if blur else 0
        if blur and render.motion_blur_shutter > 1:
            self.notes.append("The shutter of Forge is open for one frame at most")
        if film:
            if not shutil.which("ffmpeg"):
                raise RuntimeError("A film needs FFmpeg on PATH")
            movie = {"fps": fps, "size": [width // 2 * 2, height // 2 * 2], "path": look.path, "spp": spp,
                     "shutter": shutter, "exposure": exposure,
                     "shots": [{"id": f"{i + 1} {s['camera']}"[:60], "scene": file.name, "camera": s["camera"],
                                "start": s["start"] / fps, "frames": s["frames"]}
                               for i, s in enumerate(written.shots)]}
            plan = self.home / f"{stem()}.json"
            plan.write_text(json.dumps(movie, indent=2, ensure_ascii=False), "utf-8")
            self.command = [self.program, "film", plan.name]
            self.cache, self.file = self.home / ".forge-cache", None
        else:
            self.file = self.home / f"{stem()}-{first:04}.png"
            self.command = [self.program, "render", "--gltf", file.name, "--camera", written.shots[0]["camera"],
                            "--fps", str(fps), "--start", str(first), "--width", str(width), "--height", str(height),
                            "--path", look.path, "--force", "--out", self.file.name]
            if look.path != "ink":
                self.command += ["--spp", str(spp), "--shutter", str(shutter), "--exposure", f"{exposure:.4f}"]

    def start(self):
        self.log = tempfile.TemporaryFile()
        self.answer = tempfile.TemporaryFile()
        hidden = {"creationflags": subprocess.CREATE_NO_WINDOW} if sys.platform == "win32" else {}
        try:
            self.process = subprocess.Popen(self.command, cwd=self.home, stdin=subprocess.DEVNULL, stdout=self.answer,
                                            stderr=self.log, **hidden)
        except OSError as e:
            raise RuntimeError(f"{self.program} does not start. Is it the Forge program?") from e

    def running(self):
        return self.process.poll() is None

    def progress(self):
        seconds = time.time() - self.began
        if not self.film:
            return f"Rendering, {seconds:.0f} s"
        done = sum(f.stat().st_mtime >= self.began for f in self.cache.glob("*.ffa")) if self.cache.is_dir() else 0
        return f"Frame {min(done, self.total)} of {self.total}, {seconds:.0f} s"

    def stop(self):
        if self.process and self.running():
            self.process.kill()
            self.process.wait()

    def finish(self):
        """The file, or an error with the last words of Forge."""
        def text(stream):
            stream.seek(0)
            words = stream.read().decode("utf-8", "replace").strip()
            stream.close()
            return words
        said, answer = text(self.log), text(self.answer)
        if self.process.returncode:
            words = said.splitlines()[-1] if said else ""
            if answer.startswith("{"):
                words = json.loads(answer).get("error", words)
            raise RuntimeError(words or f"Forge stopped with code {self.process.returncode}")
        self.notes += [line[6:].rstrip(".") for line in said.splitlines() if line.startswith("Note: ")]
        if self.film:
            answer = json.loads(answer)
            self.file = self.home / answer["file"]
            self.notes += [n.split(": ", 1)[-1] for n in answer.get("notes", [])]
        return self.file


def show(context, file):
    """The picture in an image editor, as after a render of Blender's own."""
    image = bpy.data.images.get(PICTURE)
    if image:
        image.filepath = str(file)
        image.reload()
    else:
        image = bpy.data.images.load(str(file))
        image.name = PICTURE
    if bpy.app.background:
        return
    windows = context.window_manager.windows
    areas = [a for w in windows for a in w.screen.areas]
    area = next((a for a in areas if a.type == "IMAGE_EDITOR"), None)
    if not area:
        bpy.ops.wm.window_new()
        area = windows[-1].screen.areas[0]
        area.type = "IMAGE_EDITOR"
    area.spaces.active.image = image


def report(text, error=False, notes=(), file=""):
    last.update(text=text, error=error, notes=list(dict.fromkeys(notes)), file=str(file))


def redraw(context):
    for window in context.window_manager.windows:
        for area in window.screen.areas:
            if area.type in {"VIEW_3D", "PROPERTIES"}:
                area.tag_redraw()


class FORGE_OT_render(bpy.types.Operator):
    """Write the scene as glTF and render it with Forge"""
    bl_idname = "forge.render"
    bl_label = "Render with Forge"

    film: BoolProperty(name="Film", description="All frames of the scene as an MP4, instead of the current one",
                       options={"SKIP_SAVE"})

    @classmethod
    def poll(cls, context):
        return job is None

    def begin(self, context):
        global job
        try:
            if context.mode != "OBJECT":
                bpy.ops.object.mode_set(mode="OBJECT")
            job = Job(context, self.film)
            job.start()
            return True
        except Exception as e:  # whatever went wrong, the panel should say it
            job = None
            report(str(e), error=True)
            self.report({"ERROR"}, str(e))
            return False

    def end(self, context):
        global job
        done, job = job, None
        try:
            file = done.finish()
            report(f"{'Film' if done.film else 'Picture'} ready in {time.time() - done.began:.1f} s", False, done.notes,
                   file)
            if not done.film:
                show(context, file)
            for note in last["notes"]:
                self.report({"WARNING"}, note)
            self.report({"INFO"}, f"Saved {file}")
            return {"FINISHED"}
        except Exception as e:
            report(str(e), True, done.notes)
            self.report({"ERROR"}, str(e))
            return {"CANCELLED"}

    def execute(self, context):
        """From a script or without a window: wait for the result."""
        if not self.begin(context):
            return {"CANCELLED"}
        job.process.wait()
        return self.end(context)

    def invoke(self, context, event):
        if not self.begin(context):
            redraw(context)
            return {"CANCELLED"}
        self.timer = context.window_manager.event_timer_add(.25, window=context.window)
        context.window_manager.modal_handler_add(self)
        redraw(context)
        return {"RUNNING_MODAL"}

    def modal(self, context, event):
        if event.type != "TIMER":
            return {"PASS_THROUGH"}
        redraw(context)
        if job and job.running():
            return {"PASS_THROUGH"}
        context.window_manager.event_timer_remove(self.timer)
        if job is None:
            return {"CANCELLED"}
        return self.end(context)


class FORGE_OT_stop(bpy.types.Operator):
    """Stop Forge. Finished frames of a film stay and are used the next time"""
    bl_idname = "forge.stop"
    bl_label = "Stop"

    @classmethod
    def poll(cls, context):
        return job is not None

    def execute(self, context):
        global job
        job.stop()
        report("Stopped", False, job.notes)
        job = None
        redraw(context)
        return {"FINISHED"}


class FORGE_OT_open(bpy.types.Operator):
    """Open the folder with the pictures, the films and the scene file"""
    bl_idname = "forge.open"
    bl_label = "Open folder"

    def execute(self, context):
        bpy.ops.wm.path_open(filepath=str(folder()))
        return {"FINISHED"}


class ForgeSettings(bpy.types.PropertyGroup):
    path: EnumProperty(name="Look", items=LOOKS, default="film")
    samples: IntProperty(name="Paths per pixel", default=64, min=1, max=4096,
                         description="More paths take longer and leave less noise")


class ForgePreferences(bpy.types.AddonPreferences):
    bl_idname = __package__
    program: StringProperty(name="Forge program", subtype="FILE_PATH",
                            description="forge.exe on Windows, forge on Linux. Empty: the one on PATH")

    def draw(self, context):
        self.layout.prop(self, "program")


def wrapped(column, text, width, icon="NONE"):
    """Labels do not break lines by themselves."""
    line = ""
    for word in [*text.split(), None]:
        if word is None or (line and len(line) + len(word) >= width):
            column.label(text=line, icon=icon)
            line, icon = "", "BLANK1" if icon != "NONE" else "NONE"
        line += f" {word}" if line else word or ""


def draw(self, context):
    layout, look = self.layout, context.scene.forge
    width = max(24, int(context.region.width / (7.2 * context.preferences.system.ui_scale)) - 6)
    layout.row().prop(look, "path", expand=True)
    if look.path == "packed":
        layout.prop(look, "samples")
    column = layout.column(align=True)
    column.scale_y = 1.4
    if job:
        column.operator("forge.stop", icon="CANCEL")
        layout.label(text=job.progress(), icon="SORTTIME")
        return
    column.operator("forge.render", text="Render picture", icon="RENDER_STILL").film = False
    column.operator("forge.render", text="Render film", icon="RENDER_ANIMATION").film = True
    if last["text"]:
        column = layout.column(align=True)
        wrapped(column, last["text"], width, "ERROR" if last["error"] else "CHECKMARK")
    if last["notes"]:
        box = layout.box().column(align=True)
        box.label(text="What the picture lacks", icon="INFO")
        for note in last["notes"]:
            wrapped(box, note, width, "DOT")
    layout.operator("forge.open", icon="FILE_FOLDER")


class FORGE_PT_view(bpy.types.Panel):
    bl_label = "Forge"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "Forge"
    draw = draw


class FORGE_PT_render(bpy.types.Panel):
    bl_label = "Forge"
    bl_space_type = "PROPERTIES"
    bl_region_type = "WINDOW"
    bl_context = "render"
    bl_options = {"DEFAULT_CLOSED"}
    draw = draw


CLASSES = (FORGE_OT_render, FORGE_OT_stop, FORGE_OT_open, ForgeSettings, ForgePreferences, FORGE_PT_view,
           FORGE_PT_render)


def register():
    for c in CLASSES:
        bpy.utils.register_class(c)
    bpy.types.Scene.forge = PointerProperty(type=ForgeSettings)


def unregister():
    global job
    if job:
        job.stop()
        job = None
    del bpy.types.Scene.forge
    for c in reversed(CLASSES):
        bpy.utils.unregister_class(c)
