# SPDX-License-Identifier: MIT
"""Plan or repeat the comparison, one process at a time. No network access."""
import argparse
from pathlib import Path
import shutil
import subprocess as sp
import sys
import os

root=Path(__file__).resolve().parent
sets=[
    ('warm',12,1,'forge cycles eevee'),
    ('r1',12,6,'forge cycles eevee'),
    ('r2',12,6,'cycles eevee forge'),
    ('r3',12,6,'eevee forge cycles'),
    ('hq',256,6,'forge cycles eevee'),
    ('hq2',256,3,'eevee cycles forge'),
    ('postcheck',12,6,'forge cycles eevee'),
    ('m32',32,6,'forge cycles eevee'),
    ('m64',64,6,'cycles eevee forge'),
    ('m128',128,6,'eevee forge cycles'),
    ('check128',128,3,'cycles forge eevee'),
    ('check64',64,3,'forge eevee cycles'),
    ('check32',32,3,'eevee cycles forge')]
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--forge',type=Path)
p.add_argument('--blender',type=Path)
p.add_argument('--cuda-name',default='GTX 1080',help='Unique CUDA device name fragment')
p.add_argument('--vulkan-id',default='10de/1b80/0',help='Use blender --background --gpu-backend vulkan --gpu-device help')
p.add_argument('--run',action='store_true',help='Launch the GPU jobs. A dry plan is the default.')
p.add_argument('--only',choices=['main','sweep','all'],default='all')
args=p.parse_args()
target=root/'tmp-compare'
if args.run:
    if not (args.forge and args.blender and args.forge.is_file() and args.blender.is_file()):
        p.error('Pass both --forge and --blender executable paths.')
    if shutil.disk_usage(root).free<1_100_000_000:
        p.error('Free 1.1 GB for raw images and working space.')
    if target.exists() and args.only!='sweep':
        p.error('Use a clean working directory. Existing data will not be overwritten.')
    if args.only=='sweep' and not all((target/f'r{n}-{e}/times.json').is_file() for n in (1,2,3) for e in ('forge','cycles','eevee')):
        p.error('Run the main measurement before adding the sweep.')
env=dict(os.environ,FORGE_CUDA_NAME=args.cuda_name)
for j,(tag,spp,frames,names) in enumerate(sets):
    if (args.only=='main' and j>=4) or (args.only=='sweep' and j<4):
        continue
    print(tag,spp,frames,names,flush=True)
    if args.run:
        sp.run([sys.executable,'-B',root/'run.py',tag,*names.split(),'--spp',str(spp),
                '--frames',str(frames),'--output',target,'--device',args.vulkan_id,
                '--forge',args.forge.resolve(),'--blender',args.blender.resolve()],
               cwd=root,env=env,check=True)
if args.run and args.only!='main':
    sp.run([sys.executable,'-B',root/'analyse.py'],cwd=root,env=env,check=True)
