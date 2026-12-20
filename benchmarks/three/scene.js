// SPDX-License-Identifier: MIT
// Shared pinhole camera and indexed geometry for the benchmark and the interactive example.
import * as T from 'three';
const check = (v, msg) => { if (!v) throw new Error(msg); };

export function parse(bytes, expected = 6) {
  let pos = 0;
  function take(C, n) {
    const data = new C(bytes, pos, n);
    pos += 4 * n;
    return data;
  }
  const u = n => take(Uint32Array, n);
  const f = n => take(Float32Array, n);
  check(u(1)[0] === 0x46534c41 && u(6).every(a => a === 0), 'Expected untextured Forge stream');
  const materials = Array.from({length: u(1)[0]}, () => f(16));
  function mesh() {
    const [nv, nf] = u(2);
    return { nv, nf, v: f(nv * 8), faces: u(nf * 4) };
  }
  const fixed = mesh(), poses = [];
  while (pos < bytes.byteLength) poses.push({stage: f(576), moving: mesh()});
  check(poses.length === expected && materials.length === 14, 'Incorrect shot');
  check(poses.every(p => p.moving.nf + fixed.nf === 109240), 'Incorrect triangle count');
  return {materials, fixed, poses};
}

export function material(row) {
  const params = {
    color: new T.Color().fromArray(row), metalness: row[3], roughness: row[7],
    side: T.DoubleSide, shadowSide: T.DoubleSide,
  };
  if (row[12] === 1) {
    params.color = new T.Color(0, 0, 0);
    params.emissive = new T.Color().fromArray(row, 4);
  }
  return new T.MeshStandardMaterial(params);
}

// Use one indexed mesh per material. The tracer merges input meshes into its own groups.
export function shape(data, materials, scene, moving, raster = true) {
  const buckets = materials.map(() => []);
  const faces = data.faces;
  for (let i = 0; i < faces.length; i += 4) {
    buckets[faces[i + 3]].push(faces[i], faces[i + 1], faces[i + 2]);
  }
  const updates = [];
  buckets.forEach((g, m) => {
    if (!g.length) return;
    const geom = new T.BufferGeometry();
    const remap = new Int32Array(data.nv).fill(-1);
    const original = [];
    const index = new Uint32Array(g.length);
    for (let j = 0; j < g.length; j++) {
      const k = g[j];
      if (remap[k] === -1) remap[k] = original.push(k) - 1;
      index[j] = remap[k];
    }
    geom.setIndex(new T.BufferAttribute(index, 1));
    for (const [name, size] of [['position', 3], ['normal', 3], ['uv', 2]]) {
      const attr = new T.BufferAttribute(new Float32Array(original.length * size), size);
      if (moving) attr.setUsage(T.DynamicDrawUsage);
      geom.setAttribute(name, attr);
    }
    const mesh = new T.Mesh(geom, materials[m]);
    mesh.userData.index = m;
    mesh.userData.moving = moving;
    mesh.castShadow = mesh.receiveShadow = raster;
    mesh.frustumCulled = false;
    scene.add(mesh);
    updates.push(src => {
      const {position, normal, uv} = geom.attributes;
      for (let i = 0; i < original.length; i++) {
        const v = 8 * original[i];
        position.setXYZ(i, src.v[v], src.v[v + 1], src.v[v + 2]);
        normal.setXYZ(i, src.v[v + 3], src.v[v + 4], src.v[v + 5]);
        uv.setXY(i, src.v[v + 6], src.v[v + 7]);
      }
      position.needsUpdate = normal.needsUpdate = uv.needsUpdate = true;
      if (moving) geom.computeBoundingSphere();
    });
  });
  const update = src => updates.forEach(fn => fn(src));
  update(data);
  return update;
}

export function illuminate(scene, a, raster = true) {
  scene.background = new T.Color().fromArray(a, 16);
  const values = new Float32Array(64 * 32 * 4);
  for (let j = 0; j < values.length; j += 4) {
    values.set(a.subarray(16, 19), j);
    values[j + 3] = 1;
  }
  const env = new T.DataTexture(values, 64, 32, T.RGBAFormat, T.FloatType);
  env.mapping = T.EquirectangularReflectionMapping;
  env.colorSpace = T.LinearSRGBColorSpace;
  env.needsUpdate = true;
  scene.environment = env;
  check(a[34] === 4, 'Expected exactly four point lights');
  for (let i = 0, p = 64; i < 4; i++, p += 16) {
    const light = new T.PointLight(new T.Color().fromArray(a, p + 4), a[p + 7], 0, 2);
    light.position.fromArray(a, p);
    light.castShadow = raster;
    light.shadow.mapSize.set(512, 512);
    light.shadow.camera.near = 0.02;
    light.shadow.camera.far = 50;
    light.shadow.normalBias = 0.004;
    light.shadow.bias = -0.00004;
    scene.add(light);
  }
}

export function aim(camera, a, width = 512, height = 288) {
  check(a[11] === 0, 'Use the pinhole scene');
  const basis = new T.Matrix4().makeBasis(new T.Vector3().fromArray(a, 4),
    new T.Vector3().fromArray(a, 8), new T.Vector3().fromArray(a, 12).negate());
  camera.position.fromArray(a);
  camera.quaternion.setFromRotationMatrix(basis).normalize();
  camera.fov = 2 * Math.atan(18 * height / (width * a[3])) * 180 / Math.PI;
  camera.clearViewOffset();
  camera.updateProjectionMatrix();
  camera.updateMatrixWorld(true);
}
