#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Recompute the evidence in docs/film-tests.md using the Python standard library."""
import csv
import json
from pathlib import Path
import re
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "benchmarks" / "results" / "t4"


def require(test, name):
    if not test:
        raise ValueError(name)


def load(name):
    return json.loads((DATA / (name+".json")).read_bytes())


def same(rows, *keys):
    for k in keys:
        require(len({x[k] for x in rows}) == 1, "image mismatch in " + k)
        require(re.fullmatch("[0-9a-f]{64}", rows[0][k]), "invalid digest")


def visibility():
    info = load("visibility")
    keys = ["packed", "bound", "tiles", "mask"]
    require(set(info["modules"]) == set(keys), "trial set")
    require(info["modules"]["packed"] == info["modules"]["tiles"], "baseline modules")
    require([r["case"] for r in info["runs"]] == ["meridian","eclipse","exposure"], "coverage")
    for run in info["runs"]:
        jobs = run["samples"]
        same(jobs, "hdr", "png")
        require(run["equal"] and len(jobs)==36, "repeat count")
        for i in range(-1,8):
            group = [r for r in jobs if r["round"] == i]
            require(len(group)==4 and set(r["key"] for r in group)==set(keys), "incomplete block")
        times = [median(r["gpu_trace_ms"] for r in jobs if r["round"]>=0 and r["key"]==k) for k in keys]
        print("candidate trace ms", run["case"], *[round(t,3) for t in times])


def rays():
    series = load("rays")
    require(set(series)=={"meridian","eclipse","reverse"}, "ray test scenes")
    for scene, rows in series.items():
        require([r["pass_id"] for r in rows]==list(range(8)), "counter repetitions")
        require([r["measured"] for r in rows]==[False,True,True,False]*2, "counter order")
        same(rows, "raw", "png")
        for row in rows:
            require(row["measured"]==("rays" in row), "instrumentation")
            if not row["measured"]:
                continue
            q = row["rays"]
            require(q == rows[1]["rays"], "unstable counter")
            require(q["primary"]==512*288*27, "primary")
            total = q["primary"]+q["continuation"]+q["shadow"]
            require(q["moving_walks"]==total, "moving")
            require(total - q["occluded"] <= q["static_walks"] <= total, "static")
            require(q["boxes"] >= total+q["static_walks"], "boxes")
            require(q["triangles"]>=q["surfaces"]>0, "surfaces")
            require(q["lamps"]>=q["weighted_lamps"]>=q["shadow"]>=q["occluded"]>0, "lamps")
            require(0<q["peak_stack"]<=43, "peak stack")
        print("count", scene, total, q["boxes"], q["triangles"], q["peak_stack"])
    reverse = load("reverse")
    require(reverse["complete"] and (reverse["width"],reverse["height"],reverse["spp"]) ==
            (1920,1080,432), "guarded frame")
    f = reverse["frames"][0]
    require(f["queue_checks"]>=f["queue_waits"]>0 and f["gpu_post_ms"]>0, "queue")
    with (DATA/"reel.csv").open(newline="", encoding="utf-8-sig") as src:
        reel = list(csv.DictReader(src))
    require([int(r["frame"]) for r in reel]==list(range(600)), "reel timeline")
    print("reel seconds", *[round(sum(float(r[k]) for r in reel)/1000,3)
                            for k in ("gpu_trace_ms","gpu_post_ms","frame_ms","write_ms")])


def changed(a,b,n,cut):
    require(len(a)==len(b)==n and len(set(a))==len(set(b))==n, "frozen or missing frames")
    require(all(re.fullmatch("[0-9a-f]{32}", f) for f in a+b), "decode digest")
    require([i for i in range(n) if a[i]!=b[i]]==list(cut), "unexpected changes")


def edit():
    info=load("cut")
    d=info["decoded"]
    changed(d["a"], d["b"], 120, range(108,120))
    require(d["c"]==d["b"]+d["a"], "reorder")
    jobs=info["cache"]
    require([r["new"] for r in jobs]==[120,5,0,120,120,0,12,12,0], "draft coverage")
    for job in jobs+info["mux"]:
        w,h=map(int,job["size"].split("x"))
        require(job["new"]+job["reuse"]==job["frames"], "reuse total")
        require(job["samples"]==w*h*job["new"]*{320:3,512:6,1920:24}[w], "work total")
    require(all(row["new"]==0 for row in info["mux"]), "remux should reuse all frames")
    print("draft ms", jobs[4]["ms"],jobs[7]["ms"],"remux ms",*[r["ms"] for r in info["mux"]])


def full_hd():
    info = load("film")
    movie = info["project"]
    require(movie == json.loads((ROOT / "examples/film.json").read_bytes()), "movie example")
    w, h = movie["size"]
    fps, spp = movie["fps"], movie["spp"]
    dial, halo = movie["shots"]
    require((w,h,fps,spp,movie["shutter"]) == (1920,1080,60,40,5), "movie settings")
    require(info["earlier_edit"]["id"] == dial["id"] == "dial" and
            info["earlier_edit"]["light"] == {"to":3, "last":12} and
            dial["light"] == {"to":.12, "last":12}, "light envelope")
    end = dial["seconds"] * fps
    total = end + halo["seconds"] * fps
    first = end - dial["light"]["last"]
    changes = range(first,end)
    decoded = info["decoded"]
    require(decoded["changed"] == list(changes), "reported change")
    changed(decoded["old"]["frames"], decoded["edit"]["frames"], total, changes)
    p, before, q, after, final = info["jobs"]
    for row, expected in zip((p,before,q,after,final), (total,total,len(changes),len(changes),0)):
        require(row["ok"] and row["new"] == expected and row["reuse"] == total-expected, "work")
        require(row["size"] == "1920x1080" and row["fps"] == fps and row["frames"] == total, "profile")
        require(row["samples"] == w*h*spp*expected, "sample budget")
    require(q["ranges"] == after["ranges"] == {"dial":[[first,end]]}, "cache miss range")
    for record, job in ((decoded["old"],before), (decoded["edit"],after)):
        require(record["bytes"] == job["bytes"] and re.fullmatch("[0-9a-f]{64}",record["sha256"]), "mp4 digest")
        require(record["info"] == {"width":w,"height":h,"avg_frame_rate":"60/1",
                                   "duration":"4.000000","nb_frames":"240"}, "video format")
        require(job["ms"] > 0 and job["trace_ms"] > 0 and job["post_ms"] > 0, "wall time")
    a,b = info["preview"]
    require(a["picks"] == b["picks"] and sum(map(len,a["picks"].values())) == 10, "preview picks")
    require([a["new"],b["new"],b["reuse"]] == [10,2,8], "preview reuse")
    require(sum(i in changes for i in a["picks"]["dial"]) == b["new"], "affected preview")
    print("full HD ms",before["ms"],after["ms"],"ratio",round(before["ms"]/after["ms"],3),
          "primary samples saved",before["samples"]-after["samples"])


def review():
    info = load("replay")
    initial, first, undo, repeat = info["preview"]
    require(initial["remaining"] == first["samples"] == 6*320*180*3, "comparison reservation")
    require(undo["remaining"] == repeat["samples"] == 0, "cached sheet")
    require(first["bytes"] == repeat["bytes"] == 1147672, "contact bytes")
    for row in (first, repeat):
        require(row["picks"] == {"before":[108,113,119],"after":[108,113,119]}, "comparison picks")
        require(row["changed"] == 12 and row["frames"] == 6, "comparison length")
    source, plan, second, third = info["replay"]
    a,b,c = info["frames"]
    require(len(a) == len(set(a)) == 20 and all(re.fullmatch("[0-9a-f]{32}",x) for x in a), "source")
    require(b == a+a[8:][::-1] and c == a[8:][::-1]+a, "replay decoded order")
    require(source["samples"] == 20*512*288*6 and source["new"] == 20, "replay draft")
    for item,n in zip((plan,second,third),(20,32,32)):
        require(item["new"] == item["samples"] == 0 and item["reuse"] == n, "replay reuse")
    print("compare ms",first["ms"],repeat["ms"],"replay and reorder ms",second["ms"],third["ms"])


if __name__=="__main__":
    visibility()
    rays()
    edit()
    full_hd()
    review()
