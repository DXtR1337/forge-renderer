# SPDX-License-Identifier: MIT
"""One process at a time. Compare elapsed times at post-write markers, including warm-up."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess as sp
import time

ROOT=Path(__file__).resolve().parent
def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()

def hardware():
    try:
        return sp.check_output(['nvidia-smi','--query-gpu=name,driver_version,temperature.gpu,utilization.gpu,memory.free,clocks.current.graphics','--format=csv,noheader,nounits'], text=True, timeout=5).strip()
    except (OSError,sp.SubprocessError):
        return None

def job(opts,mode):
    dest=opts.output/(opts.tag+'-'+mode)
    need=opts.width*opts.height*12*opts.frames+max(256,opts.reserve_mb)*1_000_000
    if shutil.disk_usage(ROOT).free<need:
        raise RuntimeError("Not enough disk headroom")
    dest.mkdir(parents=True,exist_ok=False)
    if mode=='forge':
        args=[opts.forge,'render','--input',opts.scene,'--width',opts.width,'--height',opts.height,
              '--spp',opts.spp,'--frames',opts.frames,'--start',95,'--shutter',1,
              '--fps',24,'--filter','off','--rows',0,'--path','packed','--batch',1,
              '--stats',dest/'stats.csv','--discard','--pfm',dest/'rgb.pfm']
    else:
        device=['--gpu-backend','vulkan','--gpu-device',opts.device,'--gpu-device-no-fallback'] if mode=='eevee' else []
        args=[opts.blender,'--background','--factory-startup','--disable-autoexec','--threads',4,
              *device,'--python-exit-code',1,'--python',ROOT/'blender_job.py','--',
              opts.scene,dest,mode,opts.width,opts.height,opts.spp,opts.frames,95]
    args=list(map(str,args))
    gpu=hardware()
    print('START',dest.name,'gpu',gpu,flush=True)
    env=dict(os.environ,PYTHONDONTWRITEBYTECODE="1",OMP_NUM_THREADS="1",OPENBLAS_NUM_THREADS="1")
    with (dest/'process.log').open('xb') as log:
        timestamps=[]
        t0=time.perf_counter()
        with sp.Popen(args,cwd=dest,stdin=sp.DEVNULL,stdout=sp.PIPE,stderr=sp.STDOUT,env=env) as p:
            for line in iter(p.stdout.readline,b''):
                tick=time.perf_counter()
                log.write(line)
                if (mode=='forge' and re.match(br'^Frame [0-9]+ [|]',line)) or (mode!='forge' and line.startswith(b'SAMPLE {')):
                    timestamps.append(round(1000*(tick-t0),4))
                if b'CUDA_SELECTION' in line or b'DONE ' in line:
                    print(line.decode('utf-8','replace').strip(),flush=True)
            status=p.wait()
        total=round((time.perf_counter()-t0)*1000,4)
    if status or len(timestamps)!=opts.frames:
        print((dest/'process.log').read_text(encoding="utf-8",errors="replace")[-1400:])
        raise RuntimeError(f"{mode} exited {status}, received {len(timestamps)} frame markers")
    ext='pfm' if mode=='forge' else 'exr'
    images=sorted(dest.glob('rgb*.'+ext))
    if len(images)!=opts.frames or min(p.stat().st_size for p in images)<opts.width*opts.height*12:
        raise RuntimeError("missing or short image")
    if mode=='forge':
        with (dest/'stats.csv').open() as s:
            internal=list(csv.DictReader(s))
    else:
        internal=json.loads((dest/'blender.json').read_text())['frames']
    assert [int(r["frame"]) for r in internal]==list(range(95,95+opts.frames))
    deltas=[round(b-a,4) for a,b in zip(timestamps,timestamps[1:])]
    record=dict(tag=opts.tag,engine=mode,width=opts.width,height=opts.height,spp=opts.spp,
                scene_sha256=sha(opts.scene),input_frames=opts.frames,first_ms=timestamps[0],
                total_ms=total,finish_ms=timestamps,next_ms=deltas,pre=gpu,post=hardware(),
                internal_frames=internal,outputs={p.name:sha(p) for p in images})
    (dest/'times.json').write_text(json.dumps(record,indent=2),encoding='utf-8')
    median=round(statistics.median(deltas),2) if deltas else None
    print("END",dest.name,"first",timestamps[0],"median",median,"total",total,"free",shutil.disk_usage(ROOT).free//1000000,flush=True)

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('tag')
    p.add_argument('engines',nargs='+',choices=['forge','cycles','eevee'])
    p.add_argument('--reserve-mb',type=int,default=480,help='minimum free space after writing the raw frames')
    p.add_argument('--width',type=int,default=512)
    p.add_argument('--height',type=int,default=288)
    p.add_argument('--spp',type=int,default=12)
    p.add_argument('--frames',type=int,default=6)
    p.add_argument('--forge',type=Path,default=ROOT/'pinned'/'forge.exe')
    p.add_argument('--blender',type=Path,default=os.environ.get('BLENDER_EXE','blender'))
    p.add_argument('--device',default=os.environ.get('VULKAN_ID','0'))
    p.add_argument('--scene',type=Path,default=ROOT/'meridian.forge')
    p.add_argument('--output',type=Path,default=ROOT/'runs')
    opts=p.parse_args()
    for attr in ['forge','scene','output']:
        setattr(opts,attr,getattr(opts,attr).resolve())
    for selected in opts.engines:
        job(opts,selected)
