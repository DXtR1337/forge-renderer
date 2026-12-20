# SPDX-License-Identifier: MIT
"""Aggregate complete runs. Preserve measured observations and render identical RGB previews."""
import csv
import json
from pathlib import Path
import statistics as st
import hashlib
from compare import DATA, ROOT, MODES, image, quality, curve, display, read, np, cv2

def median(x):
    return round(float(st.median(x)),5)

def sha(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()

def observations():
    result={}
    for folder in sorted(DATA.iterdir()):
        if not (folder/'times.json').is_file(): continue
        r=json.loads((folder/'times.json').read_text())
        assert r['scene_sha256']==sha(ROOT/'meridian.forge')
        assert len(r['finish_ms'])==len(r['internal_frames'])==len(r['outputs'])==r['input_frames']
        assert np.allclose(np.diff(r['finish_ms']),r['next_ms'])
        assert r['first_ms']==r['finish_ms'][0] and r['total_ms']>=r['finish_ms'][-1]
        assert [int(row['frame']) for row in r['internal_frames']]==list(range(95,95+r['input_frames']))
        assert min([r['first_ms']]+r['next_ms'])>0
        for filename,digest in r['outputs'].items():
            f=folder/filename
            if f.is_file(): assert sha(f)==digest
        result[folder.name]=r
    return result

def summarize(rows):
    assert len({(r['engine'],r['spp'],r['input_frames'],r['scene_sha256']) for r in rows})==1
    ms=[s for r in rows for s in r['next_ms']]
    return dict(passes=len(rows),frame_intervals=len(ms),
                first_ms=median([r['first_ms'] for r in rows]), total_ms=median([r['total_ms'] for r in rows]),
                median_ms=median(ms),mean_ms=round(st.mean(ms),5),min_ms=min(ms),max_ms=max(ms),
                p95_ms=round(float(np.percentile(ms,95)),5),individual_medians_ms=[median(r['next_ms']) for r in rows])

def measure(mode,tag,out):
    dst=out/'frames'
    dst.mkdir(exist_ok=True)
    stats=[]
    temporal=[]
    previous=None
    for i in range(6):
        a,b=image(tag,mode,i),image('hq',mode,i)
        assert np.isfinite(a).all() and a.shape==b.shape==(288,512,3)
        f=dst/f'{mode}-{tag}-{95+i}.png'
        pixels=display(a)
        payload=cv2.imencode('.png',pixels[:,:,::-1],[cv2.IMWRITE_PNG_COMPRESSION,6])[1]
        assert np.array_equal(cv2.imdecode(payload,-1)[:,:,::-1],pixels)
        f.write_bytes(payload.tobytes())
        stats.append(quality(a,b))
        err=curve(a)-curve(b)
        if previous is not None:
            temporal.append(float(np.sqrt(np.mean(np.square(err-previous,dtype=np.float64)))))
        previous=err
    summary={k:float(st.mean(row[k] for row in stats)) for k in stats[0]}
    summary['temporal_delta_rmse_curve']=float(st.mean(temporal))
    return dict(mean=summary,frames=stats,delta_rmse=temporal)

def export(out):
    out.mkdir(exist_ok=True,parents=True)
    obs=observations()
    measurements={}
    for spp,tag in [(12,'r1'),(32,'m32'),(64,'m64'),(128,'m128'),(256,'hq')]:
        rows={}
        for m in MODES:
            trials=['r1','r2','r3'] if spp==12 else [tag]
            jobs=[obs[f"{t}-{m}"] for t in trials]
            assert all(x['spp']==spp and x['input_frames']==6 for x in jobs)
            rows[m]=dict(timing=summarize(jobs),tag=tag,quality=measure(m,tag,out) if tag!='hq' else None)
            if tag=='hq': measure(m,tag,out)
        measurements[str(spp)]=rows
    for b in (4,16):
        probe=DATA/f'batch{b}-forge'
        if probe.exists():
            for n in range(95,98):
                raw=f'rgb-{n:06}.pfm'
                assert sha(probe/raw)==sha(DATA/'hq-forge'/raw)
            (out/f'batch-{b}.csv').write_bytes((probe/'stats.csv').read_bytes())
    extra=['postcheck','check32','check64','check128','hq2']
    controls={tag:{m:summarize([obs[tag+'-'+m]]) for m in MODES} for tag in extra if all(tag+'-'+m in obs for m in MODES)}
    data=dict(format=1,scene_sha256=sha(ROOT/'meridian.forge'),measurements=measurements,controls=controls,runs=obs)
    (out/'results.json').write_text(json.dumps(data,indent=2,allow_nan=False),encoding='utf-8')
    with (out/'frames.csv').open('w',newline='',encoding='utf-8') as f:
        writer=csv.writer(f)
        writer.writerow(['role','run','renderer','samples','frame','launch_to_saved_ms','interval_after_previous_ms','process_ms'])
        for key,r in obs.items():
            tag=r['tag']
            role='warmup' if tag=='warm' else 'main' if tag in ('r1','r2','r3') else 'control' if tag in controls else 'sweep'
            for i,finish in enumerate(r['finish_ms']):
                writer.writerow([role,tag,r['engine'],r['spp'],95+i,finish,'' if not i else r['next_ms'][i-1],r['total_ms']])
    for n,rows in measurements.items():
        print(n,[(k,round(v['timing']['median_ms'],2),round(v['timing']['total_ms'],1)) for k,v in rows.items()])
    return data

if __name__=='__main__': export(ROOT/'report')
