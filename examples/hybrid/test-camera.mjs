// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict'
import { test } from 'node:test'
import { capture, readTrack, withTrack } from './forge-camera.mjs'

const options={width:512,height:288}
const rightHanded=[1,2,3,36, 1,0,0,5, 0,1,0,0, 0,0,-1,0]
const makeCamera=()=>({
  isPerspectiveCamera:true, filmOffset:0, focus:5,
  updateProjectionMatrix(){}, updateWorldMatrix(){},
  matrixWorld:{elements:[1,0,0,0, 0,1,0,0, 0,0,1,0, 1,2,3,1]},
  projectionMatrix:{elements:[2,0,0,0, 0,32/9,0,0, 0,0,-1,-1, 0,0,-.2,0]}
})
function scene(n=1) {
  // One 128² texture, one material, empty meshes and an unaligned buffer view.
  const at=4+24+65536+4+64+8
  const b=new Uint8Array(new ArrayBuffer(17+at+n*2312),11,at+n*2312)
  const v=new DataView(b.buffer,b.byteOffset,b.byteLength)
  v.setUint32(0,0x46534c41,true)
  v.setUint32(4,1,true)
  v.setUint32(28+65536,1,true)
  for(let i=0;i<n;i++) {
    rightHanded.forEach((value,k)=>v.setFloat32(at+i*2312+k*4,value,true))
    v.setFloat32(at+i*2312+60,27,true) // unused field must be preserved
    v.setFloat32(at+i*2312+128,i/24,true)
  }
  return b
}
test('Z-up and Three Y-up preserve orientation, zoom and focus',()=>{
  const cam=makeCamera()
  // A forward vector can contain IEEE negative zero when the Z column flips.
  assert.deepEqual(capture(cam,options).map(x=>x+0),rightHanded)
  const row=capture(cam,{...options,up:'Y',aperture:.125})
  assert.deepEqual(row.map(x=>x+0),[1,-3,2,36, 1,0,0,5, 0,0,1,.125, 0,1,0,0])
  cam.projectionMatrix.elements[0]*=2
  cam.projectionMatrix.elements[5]*=2
  assert.equal(capture(cam,options)[3],72)
})
test('centred pinhole and rigid transforms enforced',()=>{
  for (const change of [{isPerspectiveCamera:false},{filmOffset:.5},{view:{enabled:true}},{isArrayCamera:true}])
    assert.throws(()=>capture({...makeCamera(),...change},options),RangeError)
  for (const change of [{focus:0},{aperture:-1},{width:0},{height:200},{up:'X'}])
    assert.throws(()=>capture(makeCamera(),{...options,...change}),RangeError)
  for (const scale of [2,-1,NaN]) {
    const cam=makeCamera()
    cam.matrixWorld.elements[0]=scale
    assert.throws(()=>capture(cam,options),RangeError)
  }
})
test('read and patch only the 15 active camera floats, with the original pose order',()=>{
  const a=scene(6), before=Uint8Array.from(a)
  const r=readTrack(a)
  assert.equal(r.length,6)
  r.forEach((row,i)=>{row[0]=10+i; row[15]=0})
  const b=withTrack(a,r,{shutter:3})
  assert.deepEqual(a,before)
  assert.deepEqual(readTrack(b).map(r=>r[0]),[10,11,12,13,14,15])
  assert.ok(readTrack(b).every(row=>row[15]===27))
  assert.deepEqual(withTrack(b,readTrack(a)),a)
  assert.throws(()=>withTrack(a,r,{shutter:5}),/shutter/)
  assert.throws(()=>withTrack(a,r.slice(1)),/One camera/)
  r[5][11]=NaN
  assert.throws(()=>withTrack(a,r),RangeError)
  assert.deepEqual(a,before)
})
test('malformed streams fail without allocating count-sized geometry',()=>{
  const a=scene()
  for (const i of [0,5,2500,65560,a.length-2312,a.length-5, a.length-1])
    assert.throws(()=>readTrack(a.subarray(0,i)),RangeError)
  a.fill(255,4,8)
  assert.throws(()=>readTrack(a),/count/)
  a.fill(0,0,4)
  assert.throws(()=>readTrack(a),/signature/)
})
