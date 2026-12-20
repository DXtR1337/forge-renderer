#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Compare exposure proxies on the same recorded taps and the Darkroom display transform."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import statistics
import sys
import time
import zlib

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/"tools"))
import lightprint as lp


def check(ok, why):
    if not ok:
        raise ValueError(why)


def read(path,plate,small):
    import numpy as np
    w,h,n = plate.width,plate.height,len(plate.phases)
    info = lp.recover(path)
    check(info["compact"] == small and info["source"] == plate.identity, "wrong print")
    proxy = np.empty((h,w,n,4,3), "u1")
    payload = 0
    common = {}
    with path.open("rb") as src:
        for tag, data in lp.chunks(src):
            if tag in (b"fgPQ",b"fgPV"):
                decode = lp.unpack_compact if small else lp.unpack
                proxy[:, :, :, data[0]] = decode(data[1:],w,h,n)
                payload += len(data)-1
            if tag in (b"fgSC",b"IDAT",b"fgED"):
                common.setdefault(tag.decode(),[]).append(hashlib.sha256(data).hexdigest())
    check(hashlib.sha256(proxy).hexdigest() == info["preview"],"changed during read")
    return proxy, dict(file=lp.digest(path), bytes=path.stat().st_size, proxy_bytes=payload,
                       proxy=info["preview"], common=common, encode_ms=[], decode_ms=[])


def measure(plate, inp, out, repeats):
    import numpy as np
    w,h,n = plate.width,plate.height,len(plate.phases)
    live,a = read(inp,plate,False)
    small,b = read(out,plate,True)
    check(a["common"] == b["common"],"different scene, grade or visible cover")
    for i in range(-1,repeats):
        for compact in (i%2==0,i%2!=0):
            encoder,decoder,ref,results = ((lp.compact,lp.unpack_compact,small,b) if compact
                                           else (lp.prepare,lp.unpack,live,a))
            t = time.perf_counter_ns()
            packets = [encoder(live[:,:,:,g]) for g in range(4)]
            encoded = time.perf_counter_ns()
            recovered = np.empty_like(live)
            for g,d in enumerate(packets):
                recovered[:,:,:,g] = decoder(d,w,h,n)
            decoded = time.perf_counter_ns()
            check(np.array_equal(ref,recovered),"round trip")
            if i>=0:
                results["encode_ms"].append(round((encoded-t)/1e6,3))
                results["decode_ms"].append(round((decoded-encoded)/1e6,3))
            del recovered,packets
    report = dict(source=plate.identity, shape=[w,h,n], live=a, compact=b,
                  numpy=np.__version__, zlib=zlib.ZLIB_RUNTIME_VERSION, pairs=repeats, errors=[])
    lut = np.expm1(np.arange(256)*(lp.LOG_RANGE/255))/1024
    # Compare one tap at a time, then the actual sample-weighted shutter.
    full = np.zeros((3,3,h,w,3),dtype=np.float64)
    def score(step,mixes,code_error):
        for i,label in enumerate(("neutral","A8","B8")):
            truth = lp.print_curve(mixes[0,i],plate.metadata)
            data = dict(step=step,look=label,code_max=code_error)
            for k,name in enumerate(("live","compact"),1):
                developed = lp.print_curve(mixes[k,i],plate.metadata)
                diff = np.abs(truth.astype(np.int16)-developed)
                sse = int(np.sum(np.square(diff,dtype=np.int32),dtype=np.int64))
                data[name] = dict(sse=sse, max=int(diff.max()), p99=int(np.percentile(diff,99)))
            report["errors"].append(data)
    for i,p in enumerate(plate.phases):
        with plate.path.open("rb") as f:
            def plane(offset):
                f.seek(offset)
                return np.fromfile(f,dtype="<f4",count=w*h*3).reshape(h,w,3).astype(np.float64)
            total = plane(p["offset"])
            if p["index"]:
                total -= plane(p["offset"] - 8 - 4*plate.plane)
            count = p["samples"]
            A = plane(p["offset"]+plate.plane)
            B = plane(p["offset"]+2*plate.plane)
            frame = np.empty_like(full)
            frame[0,0] = total/count
            frame[0,1] = (total+7*A)/count
            frame[0,2] = (total+7*B)/count
            for k,proxy in enumerate((live,small),1):
                frame[k,0].fill(0)
                for g in range(4):
                    frame[k,0] += lut[proxy[:,:,i,g]]
                for g in (0,1):
                    frame[k,g+1] = frame[k,0]+7*lut[proxy[:,:,i,g]]
            error = int(np.max(np.abs(small[:,:,i].astype(np.int16)-live[:,:,i])))
            full += frame*(count/plate.spp)
            score(p["step"],frame,error)
            del frame,A,B,total
    score(None,full,None)
    return report


def verify(info):
    w,h,n = info["shape"]
    keep = {-(n//2), 0, n//2}
    check(info["live"]["common"] == info["compact"]["common"], "cover, scene and grade")
    check(len(info["errors"]) == 3*(n+1), "sample count")
    for mode in ("live","compact"):
        options = info[mode]
        times = [options[key] for key in ("encode_ms","decode_ms")]
        check(all(len(t) == info["pairs"] and min(t)>0 for t in times), "missing timing")
        print(mode, options["bytes"], options["proxy_bytes"], "codec ms", *map(statistics.median,times))
    def psnr(row):
        return 10*math.log10(w*h*3*255**2/row["sse"]) if row["sse"] else math.inf
    for look in ("neutral","A8","B8"):
        cases = {e["step"]:e for e in info["errors"] if e["look"]==look}
        check(set(cases) == set(range(-(n//2),n//2+1))|{None}, "phase coverage")
        for i in keep:
            check(cases[i]["code_max"] == 0 and cases[i]["live"] == cases[i]["compact"],"anchor")
        check(max(cases[i]["code_max"] for i in cases if i is not None)<=5,"excess log error")
        for mode in ("live","compact"):
            print(look,mode, "dB all", round(psnr(cases[None][mode]),3), "worst tap",
                  round(min(psnr(row[mode]) for s,row in cases.items() if s is not None),3))


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("--verify",type=Path)
    args.add_argument("--measure",type=Path,metavar=("NEGATIVE","LIVE","COMPACT"),nargs=3)
    args.add_argument("--output",type=Path)
    args.add_argument("--pairs",type=int,default=5)
    opt = args.parse_args()
    if opt.verify:
        verify(json.loads(opt.verify.read_bytes()))
    elif opt.measure and opt.output and opt.pairs>1:
        src,live,compact = opt.measure
        result = measure(lp.Negative(src),live,compact,opt.pairs)
        verify(result)
        with opt.output.open("x",encoding="utf-8") as file:
            json.dump(result,file,indent=2)
            file.write("\n")
    else:
        args.error("use --verify RESULTS or --measure NEGATIVE LIVE COMPACT --output RESULTS")
