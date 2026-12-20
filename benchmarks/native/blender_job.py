# SPDX-License-Identifier: MIT
"""Load the exact prepared .forge stream inside Blender, with no GUI or add-ons."""
import json
import os
CUDA_NAME=os.environ.get('FORGE_CUDA_NAME','GTX 1080')
import sys
import time
from pathlib import Path
from math import pi
import bpy
import numpy as np
from mathutils import Matrix

sys.path.insert(0,str(Path(__file__).resolve().parent))
from scene_io import parse

source, dest, mode, w, h, samples, nframes, start, *extra = sys.argv[sys.argv.index("--")+1:]
w,h,samples,nframes,start = map(int,(w,h,samples,nframes,start))
dest=Path(dest)
raw,mats,fixed,poses=parse(source)
assert 0 < nframes <= len(poses)
bpy.ops.wm.read_factory_settings(use_empty=True)
s=bpy.context.scene
s.name="MERIDIAN"
r=s.render
r.resolution_percentage=100
r.resolution_x=w
r.resolution_y=h
r.fps=24
r.image_settings.file_format='OPEN_EXR'
r.image_settings.color_mode='RGB'
r.image_settings.color_depth='32'
r.image_settings.exr_codec='NONE'
r.use_compositing=False
r.use_persistent_data=True
r.use_motion_blur=False
device="not queried"
if mode=='cycles':
    r.engine='CYCLES'
    c=s.cycles
    c.samples=samples
    c.use_denoising=False
    c.use_adaptive_sampling=False
    c.max_bounces=2
    c.diffuse_bounces=1
    c.glossy_bounces=2
    c.use_animated_seed=False
    c.seed=0
    if "dry" not in extra:
        prefs=bpy.context.preferences.addons['cycles'].preferences
        prefs.compute_device_type='CUDA'
        prefs.refresh_devices()
        for d in prefs.devices:
            d.use=(d.type=='CUDA' and CUDA_NAME in d.name)
        selected=[(d.type,d.name) for d in prefs.devices if d.use]
        print("CUDA_SELECTION",selected,"AVAILABLE", [(d.type,d.name) for d in prefs.devices],flush=True)
        if len(selected)!=1:
            raise RuntimeError("Requested CUDA device not selected, refusing CPU fallback")
        c.device='GPU'
        device=str(selected)
elif mode=='eevee':
    r.engine='BLENDER_EEVEE'
    s.eevee.taa_render_samples=samples
    s.eevee.use_raytracing=True
    if "dry" not in extra:
        import gpu
        try:
            device=gpu.platform.renderer_get()
        except (RuntimeError, SystemError):
            device="Vulkan device forced via CLI, no fallback"
        if CUDA_NAME not in str(device) and '--gpu-device-no-fallback' not in sys.argv:
            raise RuntimeError("Unexpected graphics device "+str(device))
else:
    raise ValueError(mode)

def link(name,data):
    ob=bpy.data.objects.new(name,data)
    s.collection.objects.link(ob)
    return ob

stage=poses[0][0]
world=bpy.data.worlds.new("Sky")
s.world=world
world.use_nodes=True
world.node_tree.nodes.get('Background').inputs['Color'].default_value=(*stage[4,:3],1.)
s.camera=link('Shot',bpy.data.cameras.new('Shot'))
s.camera.data.sensor_fit='HORIZONTAL'
s.camera.data.sensor_width=36
s.camera.data.dof.use_dof=False
s.camera.data.clip_start=.01
for i in range(int(stage[8,2])):
    q=16+i*4
    light=bpy.data.lights.new(f"Point{i}",'POINT')
    light.energy=float(stage[q+1,3])*4*pi
    light.color=stage[q+1,:3]
    light.shadow_soft_size=0.
    link(light.name,light).location=stage[q,:3]

palette=[]
for i,row in enumerate(mats):
    m=bpy.data.materials.new(f"M{i:02}")
    m.use_nodes=True
    tree=m.node_tree
    if row[12]==1:
        emit=tree.nodes.new('ShaderNodeEmission')
        emit.inputs['Color'].default_value=(*row[4:7],1)
        tree.links.new(emit.outputs[0],tree.nodes.get('Material Output').inputs[0])
        if hasattr(m.cycles,'emission_sampling'):
            m.cycles.emission_sampling='NONE'
    else:
        bs=tree.nodes.get('Principled BSDF')
        bs.inputs['Base Color'].default_value=(*row[:3],1)
        bs.inputs['Metallic'].default_value=row[3]
        bs.inputs['Roughness'].default_value=row[7]
    palette.append(m)

def floats(a):
    return np.ascontiguousarray(a,dtype='f').ravel()

def make_geo(name,pair):
    v,f=pair
    g=bpy.data.meshes.new(name)
    g.vertices.add(len(v))
    g.loops.add(3*len(f))
    g.polygons.add(len(f))
    g.vertices.foreach_set('co',floats(v[:,:3]))
    g.loops.foreach_set('vertex_index',np.ascontiguousarray(f[:,:3],dtype='i').ravel())
    g.polygons.foreach_set('loop_start',np.arange(0,3*len(f),3,dtype='i'))
    for m in palette:
        g.materials.append(m)
    g.polygons.foreach_set('material_index',np.ascontiguousarray(f[:,3],dtype='i'))
    g.polygons.foreach_set('use_smooth',np.ones(len(f),dtype=bool))
    g.update(calc_edges=True)
    g.normals_split_custom_set_from_vertices(v[:,3:6].tolist())
    link(name,g)
    return g

make_geo("Bench",fixed)
moving=make_geo("Mechanism",poses[0][1])
meta=dict(engine=r.engine,version=bpy.app.version_string,device=device,frames=[],spp=samples,
          resolution=[w,h],triangles=len(fixed[1])+len(moving.polygons))
for i,(stage,(verts,faces)) in enumerate(poses[:nframes]):
    t=time.perf_counter()
    s.frame_set(start+i)
    camera=s.camera
    camera.matrix_world=Matrix([stage[1,:3],stage[2,:3],-stage[3,:3]]).transposed().to_4x4()
    camera.location=stage[0,:3]
    camera.data.lens=float(stage[0,3])
    if i:
        moving.vertices.foreach_set("co", floats(verts[:,:3]))
        moving.update()
        moving.normals_split_custom_set_from_vertices(verts[:,3:6].tolist())
    r.filepath=str(dest/f"rgb-{start+i:06}.exr")
    bpy.context.view_layer.update()
    prepared=time.perf_counter()
    if "dry" in extra:
        coords=np.empty(len(verts)*3,dtype=np.float32)
        moving.vertices.foreach_get("co",coords)
        assert np.array_equal(coords.reshape(-1,3),verts[:,:3])
        mats_g=np.empty(len(faces),dtype=np.int32)
        moving.polygons.foreach_get("material_index",mats_g)
        assert np.array_equal(mats_g,faces[:,3])
        xyz=verts[:,:3].astype(float)
        view=(xyz-stage[0,:3]) @ stage[1:4,:3].astype(float).T
        forge=view[:,:2]/view[:,2:]*stage[0,3]*w/36+[w*.5,h*.5]
        proj=camera.calc_matrix_camera(bpy.context.evaluated_depsgraph_get(),x=w,y=h)
        matrix=np.asarray(proj@camera.matrix_world.inverted(),dtype=float)
        clip=xyz@matrix[:,:3].T+matrix[:,3]
        blender=(clip[:,:2]/clip[:,3:]+1)*[w*.5,h*.5]
        error=float(abs(forge-blender).max())
        print("PROJECTION",i,len(xyz),error)
        assert error<.002
    if "dry" not in extra:
        result=bpy.ops.render.render(write_still=True)
        if 'FINISHED' not in result or not Path(r.filepath).is_file():
            raise RuntimeError("Render result is missing")
    end=time.perf_counter()
    row=dict(frame=start+i,frame_ms=(end-t)*1000,setup_ms=(prepared-t)*1000)
    meta['frames'].append(row)
    print("SAMPLE",json.dumps(row),flush=True)
if "dry" not in extra:
    with (dest/'blender.json').open('x') as out:
        json.dump(meta,out,indent=2)
print("DONE",r.engine,device,len(meta['frames']),flush=True)
