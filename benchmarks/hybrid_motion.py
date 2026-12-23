#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Repeatable pipeline measurements. No Python callbacks in the frame path."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import sys
import time
import zipfile


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as source:
        for chunk in iter(lambda:source.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, indent=2, allow_nan=False)+"\n", encoding="utf-8")


def different_seed(dst):
    root = Path(__file__).resolve().parents[1]
    dst.mkdir(exist_ok=True)
    for src in (root/"shaders").glob("*.glsl"):
        data = src.read_bytes()
        if src.name == "trace.glsl":
            old, new = b"hash(id * 25567u + 123u)", b"hash(id * 25567u + 2313937u)"
            assert data.count(old) == 1
            data = data.replace(old, new)
        (dst/src.name).write_bytes(data)
    return digest(dst/"trace.glsl")


def monitor(smi, target):
    if not smi:
        return None
    cols = ("timestamp,name,driver_version,pstate,clocks.current.sm,clocks.current.memory,"
            "utilization.gpu,utilization.memory,memory.used,temperature.gpu,power.draw")
    return subprocess.Popen([smi,"--query-gpu="+cols,"--format=csv,nounits","--loop-ms=250"], stdout=target,
                            stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)


def remaining(args, limit):
    if args.deadline is None:
        return limit
    left = args.deadline - time.monotonic()
    if left <= 0:
        raise TimeoutError("Total run time budget exhausted")
    return min(limit, left)


def measure(tag, args):
    root = args.out
    root.mkdir(exist_ok=True, parents=True)
    mode, samples = {
        "pt60":("packed",60), "pt60b":("packed",60), "pt300":("packed",300),
        "r":("probe",5), "a":("hybrid-a",5), "b":("hybrid-b",5), "c":("hybrid",5), "film":("film",5)
    }[tag]
    if not tag.startswith("pt") and tag != "r":
        samples = args.raster_samples or args.phases
    options = ["render","--scene","meridian","--path", mode, "--width",args.width,"--height",args.height,
               "--fps",args.fps,"--start",args.start,"--frames",args.frames,"--shutter",args.phases,"--exposure",.5,
               "--refit","--batch",3,"--flush","phase","--upload","ring","--sequence","--rows",args.rows,
               "--spp",samples,"--stats-json",tag+".json"]
    if args.motion and tag not in ("pt60","pt60b","pt300","r"):
        options.extend(["--pose-ahead","--motion-window",args.motion])
    if args.kind == "nvenc": options.append("--pipe-nv12")
    if args.oidn:
        options.extend(["--filter","shared" if args.shared else "cuda","--oidn-lib",str(args.oidn)])
    else:
        options.extend(["--filter","guided"])
    seed = different_seed(root/"alternative") if tag == "pt60b" else None
    if seed:
        options.extend(["--shaders","alternative"])
    elif args.shaders:
        options.extend(["--shaders",str(args.shaders)])
    if args.count:
        options.extend(["--count-rays"])
    if args.kind == "images":
        options.extend(["--out",tag+".png"])
    elif args.kind in ("stream","nvenc"):
        options.extend(["--out","-"])
    else:
        options.extend(["--discard"])
    command = [str(args.exe)] + list(map(str, options))
    flags = 0x08000000 if sys.platform=="win32" else 0
    clocks, log, raw, target = (root/(tag+s) for s in ("-gpu.csv",".log",".json",".h264"))
    if args.kind=="nvenc": target=target.with_suffix(".mp4")
    if raw.exists() or target.exists() or log.exists():
        raise FileExistsError(tag+" already exists, use a fresh output folder")
    args_ffmpeg = []
    remaining(args, args.timeout)
    with clocks.open("xb") as gpu, log.open("xb") as events:
        smi = monitor(shutil.which("nvidia-smi"),gpu)
        enc = render = None
        try:
            t = time.perf_counter_ns()
            render = subprocess.Popen(command, cwd=root, stdout=subprocess.PIPE if args.kind in ("stream","nvenc") else events,
                                      stderr=events, stdin=subprocess.DEVNULL,creationflags=flags)
            if args.kind=="stream":
                # Elementary mezzanine for the paired comparison. The renderer
                # writes straight to the encoder through a native OS pipe.
                args_ffmpeg = ["ffmpeg","-v","error","-nostdin","-n","-f","rawvideo","-pix_fmt","rgba",
                               "-video_size",f"{args.width}x{args.height}","-framerate",str(args.fps),"-i","pipe:0",
                               "-filter_threads","1","-vf","scale=out_color_matrix=bt709:out_range=tv,format=yuv444p",
                               "-colorspace","bt709","-color_trc","bt709","-color_primaries","bt709","-c:v","libx264",
                               "-preset","veryfast","-threads",str(args.threads),"-crf","11","-f","h264",target.name]
            if args.kind=="nvenc":
                args_ffmpeg = ["ffmpeg","-v","error","-nostdin","-n","-f","rawvideo","-pixel_format","nv12",
                               "-video_size",f"{args.width}x{args.height}","-framerate",str(args.fps),"-color_range","tv",
                               "-colorspace","bt709","-color_trc","bt709","-color_primaries","bt709",
                               "-chroma_sample_location","center","-i","pipe:0","-an",
                               "-c:v","h264_nvenc","-preset","p5","-rc","constqp","-qp","16","-g",str(args.fps),
                               "-bf","2","-pix_fmt","nv12","-color_range","tv","-colorspace","bt709","-color_primaries",
                               "bt709","-color_trc","bt709","-chroma_sample_location","center",
                               "-bsf:v","h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1:video_full_range_flag=0:chroma_sample_loc_type=1",
                               "-movflags","+faststart",target.name]
            if args.kind in ("stream","nvenc"):
                enc = subprocess.Popen(args_ffmpeg,cwd=root,stdin=render.stdout,stdout=events,stderr=events,creationflags=flags)
                render.stdout.close()
            rc = render.wait(timeout=remaining(args, args.timeout))
            ec = enc.wait(timeout=remaining(args, 120)) if enc else 0
            elapsed = (time.perf_counter_ns()-t)/1e6
        finally:
            for process in (render,enc,smi):
                if process and process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=2)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait(timeout=5)
    if rc or ec:
        print(log.read_text(errors="replace")[-2000:])
        raise RuntimeError(f"{tag}: render {rc}, encode {ec}")
    frames = json.loads(raw.read_text(encoding="utf-8"))
    rows = frames["frames"]
    if not (frames["complete"] and frames["written"]==args.frames and len(rows)==args.frames
            and [r["frame"] for r in rows]==list(range(args.start,args.start+args.frames))):
        raise RuntimeError(tag+" missing frames")
    if args.device and any(args.device.lower() not in r["renderer"].lower() for r in rows):
        raise RuntimeError("Unexpected device")
    if args.kind=="images":
        files = sorted(root.glob(tag+"-*.png")) if args.frames>1 else [root/(tag+".png")]
        if len(files)!=args.frames:
            raise RuntimeError("Missing image")
    elif args.kind in ("stream","nvenc"):
        probe = subprocess.check_output(["ffprobe","-v","error","-select_streams","v:0","-count_frames",
                  "-show_entries","stream=width,height,nb_read_frames,pix_fmt,r_frame_rate,codec_name,chroma_location,color_range,color_space,color_transfer,color_primaries","-of","json",str(target)])
        stream = json.loads(probe)["streams"][0]
        if (int(stream["nb_read_frames"]),stream["width"],stream["height"],stream["pix_fmt"]) != (
             args.frames,args.width,args.height,"yuv420p" if args.kind=="nvenc" else "yuv444p"):
            raise RuntimeError(stream)
        if args.kind == "nvenc":
            if (stream.get("codec_name")!="h264" or stream.get("r_frame_rate")!=f"{args.fps}/1" or
                stream.get("color_range")!="tv" or stream.get("chroma_location")!="center" or any(stream.get(c)!="bt709" for c in ("color_space","color_transfer","color_primaries"))
                or frames.get("video_bytes")!=args.frames*args.width*args.height*3//2 or
                frames.get("video_frames")!=args.frames):
                raise RuntimeError(stream)
            print(stream,flush=True)
        files = [target]
    else:
        files=[]
    options = ["OIDN" if str(x)==str(args.oidn) else "SHADERS" if str(x)==str(args.shaders) else str(x) for x in options]
    stats = {"system":platform.system(),"architecture":platform.machine(),"renderer_sha256":digest(args.exe),
             "library_sha256":digest(args.oidn) if args.oidn else None,
             "seed_override_sha256":seed,"args":options,"encoder":args_ffmpeg,"process_ms":elapsed,
             "process_per_frame_ms":elapsed/args.frames,"images":{p.name:digest(p) for p in files},
             "timings_sha256":digest(raw),"clocks_sha256":digest(clocks)}
    if args.kind in ("stream","nvenc"):
        stats["stream"]=stream
        stats["file_bytes"]=target.stat().st_size
    display = rows[1:] or rows
    stats["median_after_first"]={k:statistics.median(r[k] for r in display) for k,v in rows[0].items()
                                 if k.endswith("_ms")}
    write(root/(tag+"-meta.json"),stats)
    print(tag,"frames",len(rows),"process",round(elapsed,2),"process/frames",round(elapsed/len(rows),2),
          "median excl first",round(stats["median_after_first"]["frame_ms"],2),
          "bake",round(sum(r.get("gpu_field_ms",0.) for r in rows),2),"ms",flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe",type=Path)
    parser.add_argument("--out",type=Path,required=True)
    parser.add_argument("--take",nargs="+",default=["pt60","a","b","c"])
    parser.add_argument("--kind",choices=["images","discard","stream","nvenc"],default="images")
    parser.add_argument("--device",default="")
    parser.add_argument("--oidn",type=Path)
    parser.add_argument("--shared",action="store_true")
    parser.add_argument("--shaders",type=Path)
    parser.add_argument("--frames",type=int,default=6)
    parser.add_argument("--width",type=int,default=1920)
    parser.add_argument("--height",type=int,default=1080)
    parser.add_argument("--start",type=int,default=238)
    parser.add_argument("--fps",type=int,default=60)
    parser.add_argument("--rows",type=int,default=176)
    parser.add_argument("--threads",type=int,default=2)
    parser.add_argument("--motion",type=int,default=0)
    parser.add_argument("--raster-samples",type=int,default=0)
    parser.add_argument("--phases",type=int,default=5)
    parser.add_argument("--timeout", type=int, default=3000)
    parser.add_argument("--deadline-seconds", type=int, help="Total wall budget across rendering and encoding jobs")
    parser.add_argument("--count",action="store_true")
    parser.add_argument("--zip",action="store_true")
    args=parser.parse_args()
    if args.timeout <= 0 or (args.deadline_seconds is not None and args.deadline_seconds <= 0):
        parser.error("Time limits must be positive")
    args.deadline = time.monotonic() + args.deadline_seconds if args.deadline_seconds else None
    if args.shared and not args.oidn: parser.error("--shared requires --oidn")
    args.exe=args.exe.resolve(strict=True)
    args.out=args.out.resolve()
    if args.oidn: args.oidn=args.oidn.resolve(strict=True)
    if args.shaders: args.shaders=args.shaders.resolve(strict=True)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    if args.kind=="images" and shutil.disk_usage(args.out.parent).free < (
            args.width*args.height*args.frames*len(args.take)*5 + (350<<20)):
        raise RuntimeError("Not enough disk for PNG outputs")
    for mode in args.take:
        measure(mode,args)
    if args.zip:
        p = args.out.with_suffix(".zip")
        with zipfile.ZipFile(p, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=2) as z:
            for path in sorted(args.out.iterdir()):
                if path.suffix in (".png",".json",".csv"):
                    z.write(path,path.name)
        print(digest(p),p.name,p.stat().st_size,flush=True)


if __name__=="__main__":
    main()
