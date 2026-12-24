#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Short, driver-local delivery regression. No decoder or network required."""
import argparse, hashlib, json, subprocess as sp, sys, tempfile
from pathlib import Path

def digest(data):
    return hashlib.sha256(data).hexdigest()

def encode(data,w,h):
    """Integer production formula and an independent BT.709 floating-point check."""
    def rgb(x,y):
        i=(y*w+x)*4
        if data[i+3]!=255:raise ValueError("Missing RGBA pixel")
        return tuple(data[i:i+3])
    ys=bytearray()
    uv=bytearray()
    maxerr=0.
    for y in range(h):
        for x in range(w):
            r,g,b=rgb(x,y)
            v=16+((11966*r+40254*g+4064*b+32768)>>16)
            target=16+219*(.2126*r+.7152*g+.0722*b)/255
            maxerr=max(maxerr,abs(v-target))
            ys.append(v)
    for y in range(0,h,2):
        for x in range(0,w,2):
            r,g,b=[sum(p) for p in zip(rgb(x,y),rgb(x+1,y),rgb(x,y+1),rgb(x+1,y+1))]
            u=128+(((1<<17)-6596*r-22188*g+28784*b)>>18)
            v=128+(((1<<17)+28784*r-26145*g-2639*b)>>18)
            mean=.2126*r+.7152*g+.0722*b
            maxerr=max(maxerr,abs(u-(128+224*(b-mean)/(4*255*1.8556))),
                       abs(v-(128+224*(r-mean)/(4*255*1.5748))))
            uv.extend((u,v))
    if maxerr>.51 or min(ys)<16 or max(ys)>235 or min(uv)<16 or max(uv)>240:
        raise ValueError(f'Colour outside range or error > 0.51. Max error {maxerr}')
    return bytes(ys+uv),maxerr

def run(binary,out,src,quick):
    def execute(flags,tag=None,expect=True,inputdata=b''):
        cmd=[binary,'render',*flags]
        if tag:cmd+=['--stats-json',str(out/(tag+'.json'))]
        p=sp.run(cmd,stdout=sp.PIPE,stderr=sp.PIPE,input=inputdata,timeout=180)
        if expect!=(p.returncode==0) or p.returncode<0:raise ValueError((cmd,p.returncode,p.stderr[-800:]))
        if not expect and p.stdout:raise ValueError('Error path wrote image data')
        return p.stdout
    rejected=[
        ['--pipe-nv12'],['--pipe-nv12','--out','-','--width','63'],
        ['--pipe-nv12','--out','-','--height','61'],['--pipe-nv12','--out','-','--audit'],
        ['--pipe-nv12','--out','-','--negative','invalid.fneg'],['--motion-window','0'],
        ['--motion-window','65'],['--motion-window','3','--path','packed'],
        ['--pose-ahead','--path','hybrid','--input','-'],['--pose-ahead','--path','packed']]
    for flags in rejected:execute(flags,expect=False)
    report={'schema':'forge-film-delivery/1','executable':digest(binary.read_bytes()),
            'invalid_cli':len(rejected),'cases':[]}
    group=[('meridian','hybrid',68,42,5,5)]
    if not quick:group.extend([('meridian','hybrid-b',68,42,3,3),('meridian','hybrid-a',68,42,3,3),
            ('eclipse','hybrid',64,36,1,1),('stream','hybrid-a',64,36,1,1),('stream','hybrid',64,36,3,3)])
    for idx,(scene,mode,w,h,ph,spp) in enumerate(group):
        frames=6
        if scene=='stream':
            sys.path.insert(0,str(src/'examples'))
            import scene as cards
            stream=out/f'{idx}.forge'
            stream.write_bytes(cards.assets()+b''.join(cards.pose(i/60) for i in range(frames*ph)))
            source=['--input',str(stream)]
        else:
            source=['--scene',scene]
        base=[*source,'--path',mode,'--start','238','--frames',str(frames),
              '--width',str(w),'--height',str(h),'--spp',str(spp),
              '--shutter',str(ph),'--fps','60','--refit','--filter','off',
              '--upload','ring','--flush','phase','--out','-']
        slow=execute(base,f'base{idx}')
        same=execute([*base,'--pose-ahead'],f'ahead{idx}')
        fast=[*base,'--pose-ahead','--motion-window','8']
        rgb=execute(fast,f'fast{idx}')
        yuv=execute([*fast,'--pipe-nv12'],f'video{idx}')
        if len(rgb)!=w*h*4*frames or len(slow)!=len(rgb) or len(yuv)!=w*h*3//2*frames:
            raise ValueError('Byte count')
        if slow!=same:raise ValueError('Race or extra edit from prefetch')
        expect=bytearray();maxerr=0.
        for begin in range(0,len(rgb),w*h*4):
            chunk,error=encode(rgb[begin:begin+w*h*4],w,h)
            expect+=chunk; maxerr=max(error,maxerr)
        if yuv!=expect:raise ValueError(('GPU conversion mismatch',digest(yuv),digest(expect)))
        t=json.loads((out/f'video{idx}.json').read_bytes())
        if not t['complete'] or t['video_bytes']!=len(yuv) or t['video_frames']!=frames:
            raise ValueError('Invalid sink statistics')
        if [x['frame'] for x in t['frames']]!=list(range(238,238+frames)):
            raise ValueError('Frame order')
        if any(s['raster_only'] for s in t['frames'])!=(scene=='meridian' and mode=='hybrid-a'):
            raise ValueError('Wrong raster-only selection')
        changes=[abs(x-y) for x,y in zip(slow,rgb) if x!=y]
        entry=dict(scene=scene,path=mode,frame_count=frames,device=t['frames'][0]['renderer'],
              size=[w,h],shutter=ph,base=digest(slow),ahead=digest(same),window=digest(rgb),
              cross_frame_changed_channels=len(changes),cross_frame_max_delta=max(changes,default=0),
              window_ms=sum(x['frame_ms'] for x in t['frames']),raw_bytes=len(rgb),
              nv12_bytes=len(yuv),nv12=digest(yuv),cpu_nv12=digest(expect),
              worst_vs_float=maxerr,refitted=sum(x['center_refit'] for x in t['frames']),
              raster_only=t['frames'][0]['raster_only'])
        if max(changes,default=0)>2:raise ValueError(entry)
        report['cases'].append(entry)
        print(scene,mode,'tested',frames,'window changed',len(changes),'max error',round(maxerr,6),flush=True)
    (out/'delivery.json').write_text(json.dumps(report,indent=2,allow_nan=False)+'\n',encoding='utf-8')
if __name__=='__main__':
    cli=argparse.ArgumentParser(description=__doc__)
    cli.add_argument('binary',type=Path);cli.add_argument('scratch',type=Path,nargs="?")
    cli.add_argument('--quick',action='store_true')
    a=cli.parse_args()
    if a.scratch:
        a.scratch.mkdir(parents=True,exist_ok=False)
        run(a.binary.resolve(),a.scratch.resolve(),Path(__file__).resolve().parents[1],a.quick)
    else:
        with tempfile.TemporaryDirectory(prefix="tmp-forge-delivery-") as root:
            run(a.binary.resolve(),Path(root),Path(__file__).resolve().parents[1],a.quick)
