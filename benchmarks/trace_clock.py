#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Disjoint in-invocation clock regions for the packed path tracer.

Generate a diagnostic shader override. The temporal samples, shade, path
selection and shadows remain unchanged. No reads in the renderer's hot
loop. Counters accumulate shader-clock ticks, not GPU elapsed timestamps.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess as sp
import tempfile

HEAD = """#extension GL_ARB_shader_clock : require
#undef FORGE_COUNT_RAYS
layout(std430,binding=7) buffer ClockData { uint ticks[]; };
uint cameraTicks=0u, pathTicks=0u, secondaryTicks=0u, shadowTicks=0u;
void countTicks(uint slot, uint value) {
    uint base = 24u*((gl_GlobalInvocationID.x+gl_GlobalInvocationID.y*37u)&1023u) + slot*2u;
    uint prev = atomicAdd(ticks[base],value);
    if (prev>0xffffffffu-value) atomicAdd(ticks[base+1u],1u);
}
"""
TAIL = """    countTicks(0u, uint(endSample-firstSample));
    countTicks(1u, pathTicks);
    countTicks(2u, cameraTicks);
    countTicks(3u, secondaryTicks);
    countTicks(4u, shadowTicks);
"""


def inject(text, before, after):
    if text.count(before)!=1:
        raise ValueError(f"Could not identify timing site {before}")
    return text.replace(before,after)


def patch(dst):
    root = Path(__file__).resolve().parents[1]
    result = {}
    for p in (root/"shaders").glob("*.glsl"):
        s = p.read_text(encoding="utf-8")
        if p.name == "common.glsl":
            s = HEAD+s
        elif p.name == "surface.glsl":
            s = inject(s, "bool shade = blocked", "uint markShadow = clock2x32ARB().x;\n    bool shade = blocked")
            s = inject(s, "#ifdef FORGE_COUNT_RAYS\n    ++shadowRays;",
                       "    shadowTicks += clock2x32ARB().x-markShadow;\n#ifdef FORGE_COUNT_RAYS\n    ++shadowRays;")
        elif p.name == "trace.glsl":
            s = inject(s,"Hit h = Hit(INF", "uint markWalk = clock2x32ARB().x;\n        Hit h = Hit(INF")
            s = inject(s, "#ifdef HORIZON\n        if (!lensed",
                       """        uint dt = clock2x32ARB().x - markWalk;
        if (k==0) cameraTicks+=dt; else secondaryTicks+=dt;
#ifdef HORIZON
        if (!lensed""")
            s = inject(s,"vec3 c = trace(", "uint markPath = clock2x32ARB().x;\n        vec3 c = trace(")
            s = inject(s,"#ifdef EMBERS\n        c = embers",
                       "        pathTicks += clock2x32ARB().x-markPath;\n#ifdef EMBERS\n        c = embers")
            s = inject(s, "    imageStore(accum, ip, sum);", TAIL+"    imageStore(accum, ip, sum);")
        data=s.encode()
        (dst/p.name).write_bytes(data)
        result[p.name]=hashlib.sha256(data).hexdigest()
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe",type=Path)
    parser.add_argument("output",type=Path)
    parser.add_argument("--oidn",type=Path)
    parser.add_argument("--prepare-only",action="store_true")
    parser.add_argument("--start",type=int,default=238)
    parser.add_argument("--width",type=int,default=1920)
    parser.add_argument("--height",type=int,default=1080)
    parser.add_argument("--spp",type=int,default=60)
    parser.add_argument("--timeout",type=int,default=120)
    a=parser.parse_args()
    if a.output.exists(): raise FileExistsError(a.output)
    with tempfile.TemporaryDirectory(prefix="tmp-forge-profile-") as directory:
        folder=Path(directory)
        hashes=patch(folder)
        if a.prepare_only:
            print("Patched in isolation",len(hashes))
            return
        stats=folder/"ticks.json"
        cmd=[a.exe.resolve(),"render","--scene","meridian","--width",a.width,"--height",a.height,
             "--start",a.start,"--frames",1,"--fps",60,"--shutter",5,"--spp",a.spp,"--exposure",.5,
             "--refit","--batch",3,"--flush","phase","--upload","ring","--sequence","--rows",176,
             "--path","packed","--count-rays","--stats-json",stats,"--shaders",folder,"--out","-"]
        if a.oidn: cmd.extend(["--filter","cuda","--oidn-lib",a.oidn.resolve()])
        cmd=list(map(str,cmd))
        p=sp.run(cmd,stdout=sp.PIPE,timeout=a.timeout,check=True)
        assert len(p.stdout)==a.width*a.height*4
        profile=json.loads(stats.read_text())
        r=profile["frames"][0]
        counters=r.pop("rays")
        total=counters["continuation"]
        ticks={"camera_intersections":counters["shadow"],
               "secondary_intersections":counters["occluded"],
               "shadow_intersections":counters["static_walks"]}
        assert total>0 and all(t>0 for t in ticks.values())
        ticks["rest_of_path"]=total-sum(ticks.values())
        assert ticks["rest_of_path"]>=0
        profile["diagnostic"]="GL_ARB_shader_clock within each invocation. Relative costs, not stage milliseconds."
        profile["rgba_sha256"]=hashlib.sha256(p.stdout).hexdigest()
        profile["shaders"]=hashes
        profile["invocation_ticks"]=ticks
        profile["fractions"]={key:t/total for key,t in ticks.items()}
        a.output.write_text(json.dumps(profile,indent=2)+"\n",encoding="utf-8")
        print(profile["fractions"])


if __name__=="__main__":
    main()
