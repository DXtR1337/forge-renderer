#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Explicit hardware check, including a zero-budget reorder and a partial edit."""
import hashlib
import json
from pathlib import Path
import subprocess as sp
import sys
import tempfile


def verify(exe, root):
    def run(*args, fail=False, stdin=None):
        p = sp.run([str(exe), *args], input=stdin, cwd=root, capture_output=True, timeout=180)
        if (p.returncode != 0) != fail:
            raise RuntimeError((args, p.stderr[-1500:], p.stdout[-300:]))
        return json.loads(p.stdout) if not fail else p

    def video(file):
        data = sp.check_output(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
          "stream=pix_fmt,width,height,r_frame_rate,color_space,color_range,codec_name,chroma_location:frame=key_frame,pict_type",
          "-of", "json", str(root/file)])
        meta = json.loads(data)
        s = meta["streams"][0]
        if (s["width"], s["height"], s["r_frame_rate"], s["pix_fmt"], s["codec_name"], s["color_space"],
                s["color_range"]) != (384, 216, "60/1", "yuv420p", "h264", "bt709", "tv"):
            raise ValueError(s)
        if s.get("chroma_location") != "center":
            raise ValueError(s)
        if not all(f["key_frame"] == 1 and f["pict_type"] == "I" for f in meta["frames"]):
            raise ValueError("Non-independent cache frame")
        raw = sp.check_output(["ffmpeg","-v","error","-xerror","-threads","1","-i",str(root/file),
                               "-pix_fmt","yuv420p","-f","rawvideo","pipe:1"])
        size = 384*216*3//2
        if len(raw) != size * len(meta["frames"]):
            raise ValueError("Incomplete decode")
        return [hashlib.sha256(raw[k:k+size]).hexdigest() for k in range(0,len(raw),size)]

    a = {"id":"a", "frames":4, "start":2.3, "orbit":[0,15]}
    b = {"id":"b", "frames":3, "start":3.4, "zoom":[1.1,1.3]}
    def movie(shots, **kwargs):
        return json.dumps({"size":[384,216], "fps":60, "path":"film", "shutter":3, "shots":shots, **kwargs})

    def make(name, shots, budget):
        return run("film", movie(shots), "--max-samples",str(budget), "--out",name, "--nvenc")
    doc = movie([a,b])
    one = make("original.mp4", [a,b], 7*384*216*3)
    if one.get("new") != 7 or one.get("encoder") != "h264_nvenc":
        raise RuntimeError(one)
    first = video("original.mp4")
    if len(set(first)) != 7:
        raise RuntimeError("Unexpected number of unique frames")
    if run("plan", doc).get("new") != 7:
        raise RuntimeError("Software encoder reused hardware entries")
    rev = dict(a,reverse=True)
    two = make("reordered.mp4", [b, rev], 0)
    if two["new"] or two["reuse"] != 7 or video("reordered.mp4") != first[4:]+first[:4][::-1]:
        raise RuntimeError(two)
    three = make("changed.mp4", [a,dict(b,ev=.7)],3*384*216*3)
    edited = video("changed.mp4")
    if three["new"]!=3 or three["reuse"]!=4 or edited[:4]!=first[:4] or edited[4:]==first[4:]:
        raise RuntimeError(three)
    run("film", movie([b], size=[386,216]), "--nvenc", "--out", "odd.mp4", fail=True)
    if (root/"odd.mp4").exists():
        raise RuntimeError("Output left behind on failure")
    q = json.dumps({"project":json.loads(doc),"action":"film"})+"\n"
    check = run("agent","--nvenc","--max-samples","0",stdin=q.encode())
    if check.get("reuse")!=7 or check.get("new")!=0 or check.get("encoder")!="h264_nvenc":
        raise RuntimeError(check)
    # A click on a moving surface must survive reverse playback. Linking
    # a different camera to the same file must invalidate only that shot.
    import runpy
    scene = runpy.run_path(str(Path(__file__).resolve().parents[1]/"examples"/"scene.py"))
    # The standard example deliberately puts a cutout in front of this
    # moving bar. Move that card behind the bar for an unambiguous pick.
    with (root/"orbit.forge").open("xb") as file:
        file.write(scene["integers"](0x46534c41,0,0,0,0,0,0,4))
        for rgb in [(.14,.14,.12),(.02,.31,.52),(.1,.1,.1),(.89,.54,.1)]:
            file.write(scene["material"](rgb))
        wall = [(-8,2,-3),(8,2,-3),(8,2,6),(-8,2,6)]
        file.write(scene["mesh"]([(wall,(0,-1,0),1)]))
        for i in range(5):
            file.write(scene["pose"](i/24))
    target = {"id":"follow","scene":"orbit.forge","frames":5,
              "macro":[.5,.5,2.4], "at":[[.4,.4],[.59,.48]], "orbit":[-6,9]}
    if run("scout", movie([target]))["macro"]["follow"]["surface"] != "moving":
        raise RuntimeError("macro target")
    raw = make("follow.mp4",[target],5*384*216*3)
    tracked = video("follow.mp4")
    if len(set(tracked)) != 5 or raw["new"] != 5:
        raise RuntimeError("static or stale target")
    trimmed = dict(target,id="trim",trim=[1,4],reverse=True)
    also = dict(target,id="other",at=[.27,.29])
    shot = make("both.mp4",[also, trimmed],5*384*216*3)
    checkfilm = video("both.mp4")
    if shot["new"]!=5 or shot["reuse"]!=3 or checkfilm[5:]!=tracked[1:4][::-1]:
        raise RuntimeError(shot)
    # A generated opaque patch with half-transparent edges exercises both
    # encoders without bundling an operator's logo or a third-party asset.
    def swatch(r, g, b):
        import zlib
        from struct import pack
        def chunk(tag, data):
            return pack(">I", len(data)) + tag + data + pack(">I", zlib.crc32(tag+data))
        y = b"\0" + bytes([r,g,b,128])*2 + bytes([r,g,b,255])*44 + bytes([r,g,b,128])*2
        return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR",pack(">IIBBBBB",48,24,8,6,0,0,0)) +
                chunk(b"IDAT", zlib.compress(y*24)) + chunk(b"IEND", b""))

    mark = root/"test-mark.png"
    mark.write_bytes(swatch(255,32,8))
    tiny = movie([dict(a,frames=2,scene="chronometer", fstop=[3,6])])
    common = ["--watermark", str(mark), "--corner", "br"]
    for engine, extra in [("cpu", []), ("nv", ["--nvenc"])]:
        file = "marked-" + engine + ".mp4"
        rec = run("film", tiny, *common, *extra, "--out", file)
        info = rec["watermark"]
        if rec["new"] != 2 or info["corner"] != "br" or info["x"] <= 192 or info["y"] <= 108:
            raise RuntimeError(rec)
        cx = info["x"] + info["width"]//2
        cy = info["y"] + info["height"]//2
        rgb = sp.check_output(["ffmpeg","-v","error","-xerror","-threads","1","-i",str(root/file),
                               "-pix_fmt","rgb24","-f","rawvideo","pipe:1"])
        for k in range(2):
            pos = ((k*216+cy)*384+cx)*3
            if any(abs(u-v)>18 for u,v in zip(rgb[pos:pos+3],(255,32,8))) or len(rgb[pos:pos+3]) != 3:
                raise RuntimeError((engine,"bad patch",rgb[pos:pos+3]))
        if run("plan", tiny, *extra, *common)["new"] != 0:
            raise RuntimeError("no reuse")
        if run("plan", tiny, *extra, *common[:-1], "tr")["new"] != 2:
            raise RuntimeError("stale mark position")
    mark.write_bytes(swatch(8,32,255))
    if run("plan", tiny, *common, "--nvenc")["new"] != 2:
        raise RuntimeError("stale mark content")
    mark.write_bytes(mark.read_bytes()[:-2])
    run("plan", tiny, *common, fail=True)
    run("plan", tiny, "--corner", "br", fail=True)
    print(json.dumps({"result":"ok","mark":["rgba","nv12"],"macro_poses":5,"macro_reused":3,"frames":7,"edited":3,"resumed":7,"agent":check},ensure_ascii=False))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="tmp-forge-nvenc-") as tmp:
        verify(Path(sys.argv[1]).resolve(strict=True), Path(tmp))
