#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Audit the sample Meridian GLB against its nine-pose scene stream with NumPy."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import numpy as np


def check(ok, label):
    if not ok:
        raise ValueError(label)


def yup(points):
    return points[..., [0,2,1]] * np.array([1.,1.,-1.])


def camera(x,y,z,w):
    check(abs(1-x*x-y*y-z*z-w*w)<1.e-6, "rotation norm")
    return np.array([[1-2*y*y-2*z*z,2*x*y-2*w*z,2*x*z+2*w*y],
                     [2*x*y+2*w*z,1-2*x*x-2*z*z,2*y*z-2*w*x],
                     [2*x*z-2*w*y,2*y*z+2*w*x,1-2*x*x-2*y*y]])


def measure(scene, motion):
    b = scene.read_bytes()
    check(hashlib.sha256(b).hexdigest()=="e6d9a9d0f47802bcef857152b9a5f4879a3bc5fb291c8309083ba316032ad0c7",
          "expected the stream recovered from Meridian-Stage.png")
    cursor = 4+6*4
    cursor += 4 + 64 * struct.unpack_from("<I",b,cursor)[0]

    def mesh():
        nonlocal cursor
        nv,nf = struct.unpack_from("<2I",b,cursor)
        cursor += 8
        vertices = np.frombuffer(b,"<f4",nv*8,cursor).reshape(nv,8)
        cursor += vertices.nbytes
        indices = np.frombuffer(b,"<u4",nf*4,cursor).reshape(nf,4)
        cursor += indices.nbytes
        return vertices,indices

    fixed, fixed_indices = mesh()
    poses = []
    for _ in range(9):
        stage = np.frombuffer(b,"<f4",576,cursor).reshape(144,4)
        cursor += stage.nbytes
        vertices,indices = mesh()
        poses.append((stage,vertices,indices))
    check(cursor==len(b),"exposure length")
    poses.sort(key=lambda t: t[0][8,0])
    times = np.array([s[8,0] for s,_,_ in poses])
    times -= times[0]
    stream = motion.read_bytes()
    check(struct.unpack_from("<4sII",stream)==(b"glTF",2,len(stream)),"GLB header")
    size,tag = struct.unpack_from("<I4s",stream,12)
    check(tag==b"JSON","missing JSON")
    doc = json.loads(stream[20:20+size])
    binary = memoryview(stream)[28+size:]
    check(len(binary)==doc["buffers"][0]["byteLength"],"GLB length")

    def get(index):
        a = doc["accessors"][index]
        view = doc["bufferViews"][a["bufferView"]]
        n = {"SCALAR":1,"VEC2":2,"VEC3":3,"VEC4":4}[a["type"]]
        fmt = {5126:"<f4",5125:"<u4"}[a["componentType"]]
        return np.ndarray((a["count"],n),dtype=fmt,buffer=binary,
                          offset=view.get("byteOffset",0)+a.get("byteOffset",0),
                          strides=(view.get("byteStride",n*4),4))

    nodes = doc["nodes"]
    by_name = {n["name"]:n for n in nodes}
    anim, = doc["animations"]
    tracks = {}
    for c in anim["channels"]:
        target = c["target"]
        sampler = anim["samplers"][c["sampler"]]
        check(np.array_equal(times,get(sampler["input"]).ravel()),"key time")
        tracks[nodes[target["node"]]["name"],target["path"]] = get(sampler["output"]).reshape(9,-1)
    check(len(tracks)==3, "animation tracks")
    primitives = {}
    for name,reference,faces in (("Set",fixed,fixed_indices),("Action",vertices,indices)):
        group = doc["meshes"][by_name[name]["mesh"]]["primitives"]
        primitive = group[0]
        primitives[name] = primitive
        check(all(g["attributes"]==primitive["attributes"] and g.get("targets")==primitive.get("targets")
                  for g in group),"shared morph and base data")
        check(np.array_equal(get(primitive["attributes"]["TEXCOORD_0"]),reference[:,6:]), "texture coordinates")
        materials = np.unique(faces[:,3])
        check(len(group)==len(materials),"material groups")
        for entry,word in zip(group,materials):
            check(np.array_equal(get(entry["indices"]).reshape(-1,3),faces[faces[:,3]==word,:3]), "topology")
    check(np.array_equal(get(primitives["Set"]["attributes"]["POSITION"]),yup(fixed[:,:3])),"set positions")
    action = primitives["Action"]
    weights = tracks["Action","weights"]
    check(weights.shape==(9,8),"weights")
    maxima = {}
    def compare(name,a,b,tol):
        err = float(np.max(np.abs(a-b)))
        check(err<=tol,f"{name} error {err}")
        maxima[name] = max(maxima.get(name,0.),err)

    for i,(stage,v,f) in enumerate(poses):
        check(np.array_equal(f,indices),"animated topology")
        ref = v[:,3:6].astype(np.float64)
        ref /= np.linalg.norm(ref,axis=1)[:,None]
        for attr,expected in (("POSITION",yup(v[:,:3])),("NORMAL",yup(ref))):
            points = get(action["attributes"][attr]).copy()
            for weight,t in zip(weights[i],action["targets"]):
                if weight:
                    points += weight * get(t[attr])
            compare(attr,points,expected,1.e-6)
            if attr=="POSITION":
                xyz = points.astype(np.float64)
        transform = camera(*tracks["Camera","rotation"][i].astype(np.float64))
        origin = tracks["Camera","translation"][i]
        compare("camera_origin",origin,yup(stage[0,:3]),1.e-7)
        compare("camera_axes",transform,yup(stage[1:4,:3]).T*[1,1,-1],1.e-6)
        for k in range(int(stage[8,2])):
            compare("lamp_origin",by_name[f"Light {k}"]["translation"],yup(stage[16+k*4,:3]),1.e-6)
        a = (v[:,:3].astype(np.float64)-stage[0,:3]) @ stage[1:4,:3].T
        g = (xyz-origin) @ transform
        check(np.all(a[:,2]>0) and np.all(g[:,2]<0),"camera facing")
        yfov = doc["cameras"][0]["perspective"]["yfov"]
        compare("screen_px", a[:,:2]*(960*stage[0,3]/36.)/a[:,2:],
                g[:,:2]*(270/np.tan(yfov*.5))/(-g[:,2:]),.001)
    return dict(sha256=hashlib.sha256(stream).hexdigest(),frames=len(poses),
                vertices=len(vertices)*len(poses),triangles=len(fixed_indices)+len(indices),
                width=960,height=540,max_abs=maxima)


if __name__=="__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("scene",type=Path)
    cli.add_argument("glb",type=Path)
    args = cli.parse_args()
    print(json.dumps(measure(args.scene,args.glb),indent=2,allow_nan=False))
