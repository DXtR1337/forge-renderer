// SPDX-License-Identifier: MIT
// A dependency-free, in-memory bridge for modest Forge shots. Assumes the same
// scene units on both sides. Call capture after updating the controls.
const fail = message => { throw new RangeError(message) }
const dot = (a,b) => a[0]*b[0]+a[1]*b[1]+a[2]*b[2]
const cross = (a,b) => [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]]
const approx = (x,y) => Math.abs(x-y) <= 1e-5 * Math.max(1,Math.abs(y))

function checked(row) {
  if (row?.length !== 16 || !Array.from(row).every(v=>Number.isFinite(v) && Math.abs(v)<=1e7))
    fail('Expected 16 finite camera values in range')
  const q = Float32Array.from(row)
  if (q[3]<=0 || q[7]<=0 || q[11]<0) fail('Invalid lens, focus or aperture')
  const [r,u,f] = [4,8,12].map(i=>q.subarray(i,i+3))
  if (![r,u,f].every(v=>approx(dot(v,v),1)) || ![dot(r,u),dot(r,f),dot(u,f)].every(x=>approx(x,0))
      || !approx(dot(cross(r,u),f),-1)) fail('Camera axes must be rigid and right handed')
  return q
}

export function capture(camera, {width, height, up='Z', focus=camera?.focus, aperture=0}={}) {
  if (!camera?.isPerspectiveCamera || camera.isArrayCamera) fail('Use a single perspective camera')
  if (![width,height].every(x=>Number.isSafeInteger(x) && x>0)) fail('Specify the output width and height')
  if (!['Y','Z'].includes(up)) fail('Expected source world up Y or Z')
  if (camera.view?.enabled || camera.filmOffset!==0) fail('Off-axis cameras are unsupported')
  camera.updateProjectionMatrix()
  camera.updateWorldMatrix(true,false)
  const m=camera.matrixWorld.elements, p=camera.projectionMatrix.elements
  if (!(p[0]>0 && p[5]>0) || !approx(p[5]/p[0],width/height) ||
      ![p[1],p[4],p[8],p[9]].every(x=>approx(x,0))) fail('Camera projection does not fit the output')
  const convert = (i,s=1) => up==='Z' ? [s*m[i],s*m[i+1],s*m[i+2]] : [s*m[i],-s*m[i+2],s*m[i+1]]
  // Forge has a 36 mm horizontal gate. The projection includes zoom.
  return Array.from(checked([...convert(12),18*p[0],...convert(0),focus,
                             ...convert(4),aperture,...convert(8,-1),0]))
}

// Locate the fixed-size camera blocks without allocating mesh buffers.
// This validates layout and bounds only. Use inspect_scene.py for raw assets.
function offsets(bytes) {
  if (!(bytes instanceof Uint8Array)) fail('Provide a Uint8Array')
  const v = new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength)
  let pos=0, textureBytes=0
  function skip(n) {
    if (n>bytes.length-pos) fail('Truncated scene at byte '+pos)
    pos+=n
  }
  function count(max) {
    skip(4)
    const n=v.getUint32(pos-4,true)
    if (n>max) fail('Unexpected count at byte '+(pos-4))
    return n
  }
  function mesh() {
    const nv=count(20_000_000), nt=count(16_000_000)
    if (nt && nv<3) fail('Missing mesh vertices')
    skip(32*nv+16*nt)
  }
  if (count(0xffffffff)!==0x46534c41) fail('Invalid Forge signature')
  for (let bank=0;bank<6;bank++) {
    const n=count(1024)*4*(128<<bank)**2
    textureBytes+=n
    if (textureBytes>2**30) fail('Texture budget exceeded')
    skip(n)
  }
  const materials=count(8192)
  if (!materials) fail('Missing materials')
  skip(64*materials)
  mesh()
  const at=[]
  while (pos<bytes.length) {
    at.push(pos)
    skip(144*16)
    mesh()
  }
  if (!at.length) fail('No camera poses')
  return at
}

export function readTrack(bytes) {
  const pos=offsets(bytes)
  const v=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength)
  return pos.map(at=>Array.from({length:16},(_,i)=>v.getFloat32(at+4*i,true)))
}

export function withTrack(bytes, rows, {shutter=1}={}) {
  const pos=offsets(bytes)
  if (![1,3,5,7,9].includes(shutter) || pos.length%shutter) fail('Incomplete shutter group')
  if (!Array.isArray(rows) || rows.length!==pos.length) fail('One camera per shutter pose is required')
  const track=Array.from(rows,checked)
  const out=new Uint8Array(bytes)
  const v=new DataView(out.buffer)
  for (let j=0;j<track.length;j++)
    for (let i=0;i<15;i++) v.setFloat32(pos[j]+i*4,track[j][i],true)
  return out
}
