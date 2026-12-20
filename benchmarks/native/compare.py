# SPDX-License-Identifier: MIT
"""Use native linear RGB; compare low samples to a higher-sample frame from the same engine."""
import os
os.environ['OPENCV_IO_ENABLE_OPENEXR']='1'
import hashlib
import json
from pathlib import Path
import numpy as np
import cv2
cv2.setNumThreads(1)

ROOT=Path(__file__).resolve().parent
DATA=ROOT/'tmp-compare'
MODES=['forge','cycles','eevee']

def read(p):
    p=Path(p)
    if p.suffix=='.pfm':
        with p.open('rb') as f:
            assert f.readline().strip()==b'PF'
            w,h=map(int,f.readline().split())
            assert float(f.readline())==-1
            im=np.fromfile(f,'<f4').reshape(h,w,3)[::-1].copy()
    else:
        im=cv2.imdecode(np.frombuffer(p.read_bytes(),dtype=np.uint8),-1)
        if im is None:
            raise OSError(str(p))
        im=im[:,:,2::-1].copy()
    assert im.dtype==np.float32 and im.shape[2]==3 and np.isfinite(im).all()
    return im

def curve(image):
    x=np.maximum(image,0.)
    return np.clip(x*(2.51*x+.03)/(x*(2.43*x+.59)+.14),0,1)

def display(image):
    a=curve(image)
    return np.rint(np.maximum(0,np.where(a<=.0031308,12.92*a,1.055*np.power(a,1/2.4)-.055))*255).astype('u1')

def quality(im,ref):
    def rms(a):return float(np.sqrt(np.mean(a.astype(float)**2)))
    x,y=curve(im),curve(ref)
    return {'rmse_rgb_linear':rms(im-ref),'rmse_rgb_curve':rms(x-y),
            'mae_rgb_curve':float(np.mean(np.abs(x-y))),
            'p95_abs_curve':float(np.percentile(abs(x-y),95)),
            'over_one_percent':float(100*np.mean(np.max(im,axis=2)>1))}

def load_job(path):
    info=json.loads((path/'times.json').read_text())
    for name,digest in info['outputs'].items():
        f=path/name
        assert hashlib.sha256(f.read_bytes()).hexdigest()==digest
        a=read(f)
        assert a.shape==(info['height'],info['width'],3)
        assert np.mean(a)>.0001 and a.std()>.01
    return info

def image(tag,mode,idx=0):
    path=DATA/(tag+'-'+mode)
    return read(sorted(path.glob('rgb*.*'))[idx])

if __name__=='__main__':
    for p in sorted(DATA.glob('*/times.json')):
        r=load_job(p.parent)
        img=image(r['tag'],r['engine'])
        print(p.parent.name,'median (ms)',round(float(np.median(r['next_ms'])),3) if r['next_ms'] else '-', 'avg RGB',img.mean((0,1)).round(4),'p99/max', round(float(np.percentile(img,99)),4),float(img.max()))
