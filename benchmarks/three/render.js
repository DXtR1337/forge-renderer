// SPDX-License-Identifier: MIT
// One WebGL2 renderer for the pinhole Meridian benchmark. Output is bottom-up linear RGB32F.
import * as T from 'three';
import { FullScreenQuad } from 'three/examples/jsm/postprocessing/Pass.js';

const settings = new URLSearchParams(location.search);
const mode = settings.get('mode');
const spp = Number(settings.get('spp'));
const count = Number(settings.get('frames'));
const width = 512, height = 288;
const traced = mode === 'path';
const raster = !traced;
const check = (v, msg) => { if (!v) throw new Error(msg); };

function parse(bytes) {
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
  check(poses.length === 6 && materials.length === 14, 'Incorrect shot');
  check(poses.every(p => p.moving.nf + fixed.nf === 109240), 'Incorrect triangle count');
  return {materials, fixed, poses};
}

function material(row) {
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
function shape(data, materials, scene, moving) {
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

function illuminate(scene, a) {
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

function aim(camera, a) {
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

function radical(n, base) {
  let sum = 0;
  for (let f = 1 / base; n > 0; f /= base) {
    sum += f * (n % base);
    n = Math.floor(n / base);
  }
  return sum;
}

function makeRaster(r, scene, camera) {
  const options = {type: T.FloatType, minFilter: T.NearestFilter, magFilter: T.NearestFilter};
  const frame = new T.WebGLRenderTarget(width, height, options);
  r.shadowMap.enabled = true;
  r.shadowMap.type = T.PCFShadowMap;
  r.shadowMap.autoUpdate = false;
  const sum = spp === 1 ? null : new T.WebGLRenderTarget(width, height, {...options, depthBuffer: false});
  const add = sum && new FullScreenQuad(new T.ShaderMaterial({
    uniforms: {image: {value: frame.texture}, norm: {value: 1 / spp}},
    blending: T.AdditiveBlending, depthTest: false, depthWrite: false, transparent: true,
    vertexShader: 'void main(){gl_Position=vec4(position.xy,0.,1.);}',
    fragmentShader: 'uniform sampler2D image; uniform float norm; void main(){gl_FragColor=vec4(texelFetch(image,ivec2(gl_FragCoord.xy),0).rgb*norm,1.);}',
  }));
  return () => {
    r.shadowMap.needsUpdate = true;
    for (let k = 0; k < spp; k++) {
      if (sum) camera.setViewOffset(width, height, radical(k + 1, 2) - .5,
        radical(k + 1, 3) - .5, width, height);
      r.setRenderTarget(frame);
      r.render(scene, camera);
      if (sum) {
        r.setRenderTarget(sum);
        r.autoClear = false;
        if (k === 0) r.clear(true, false, false);
        add.render(r);
        r.autoClear = true;
      }
    }
    return sum || frame;
  };
}

async function makeTracer(r, scene, camera) {
  const {WebGLPathTracer} = await import('three-gpu-pathtracer/src/core/WebGLPathTracer.js');
  const tracer = new WebGLPathTracer(r);
  tracer.tiles.set(1, 1);
  tracer.textureSize.set(32, 32);
  tracer.renderDelay = 0;
  tracer.renderToCanvas = tracer.rasterizeScene = tracer.dynamicLowRes = false;
  tracer.bounces = 3;
  tracer.multipleImportanceSampling = true;
  return async () => {
    tracer.setScene(scene, camera);
    tracer.reset();
    const until = performance.now() + 120000;
    do {
      tracer.renderSample();
      if (tracer.isCompiling || tracer.samples === 0) await new Promise(resolve => setTimeout(resolve, 1));
      check(performance.now() < until, 'Tracer did not finish');
    } while (tracer.samples < spp);
    check(tracer.samples === spp, 'Wrong sample count');
    return tracer.target;
  };
}

async function run() {
  const renderer = new T.WebGLRenderer({antialias: false, powerPreference: 'high-performance'});
  renderer.setSize(width, height, false);
  renderer.toneMapping = T.NoToneMapping;
  const gl = renderer.getContext();
  const dbg = gl.getExtension('WEBGL_debug_renderer_info');
  const gpu = dbg && gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL);
  check(gpu && !/swiftshader|llvmpipe|software|basic render/i.test(gpu), 'GPU required: ' + gpu);
  check(gl.getExtension('EXT_color_buffer_float'), 'RGBA32F unavailable');
  if (raster && spp > 1) check(gl.getExtension('EXT_float_blend'), 'FLOAT blending unavailable');
  const input = parse(await (await fetch('/scene')).arrayBuffer());
  const scene = new T.Scene();
  const camera = new T.PerspectiveCamera(45, width / height, 0.01, 1000);
  const mats = input.materials.map(material);
  shape(input.fixed, mats, scene, false);
  const update = shape(input.poses[0].moving, mats, scene, true);
  illuminate(scene, input.poses[0].stage);
  const render = traced ? await makeTracer(renderer, scene, camera) : makeRaster(renderer, scene, camera);
  const rgba = new Float32Array(width * height * 4);
  const rgb = new Float32Array(width * height * 3);
  const frameMs = [], projectionErrors = [];
  for (let i = 0; i < count; i++) {
    const t = performance.now();
    const pose = input.poses[i];
    if (i) update(pose.moving);
    aim(camera, pose.stage);
    // Compare projection of fixed world points with Forge's 36 mm pinhole.
    const a = pose.stage;
    let error = 0;
    for (let j = 0; j < input.fixed.nv; j += 137) {
      const p = new T.Vector3().fromArray(input.fixed.v, j * 8);
      const delta = p.clone().sub(camera.position);
      const depth = delta.dot(new T.Vector3().fromArray(a, 12));
      if (depth < .1) continue;
      const scale = width * a[3] / (36 * depth);
      const clip = p.project(camera);
      if (Math.max(Math.abs(clip.x), Math.abs(clip.y)) > 1) continue;
      error = Math.max(error,
        Math.abs(clip.x * width / 2 - scale * delta.dot(new T.Vector3().fromArray(a, 4))),
        Math.abs(clip.y * height / 2 - scale * delta.dot(new T.Vector3().fromArray(a, 8))));
    }
    check(error < .001, 'Projection mismatch');
    projectionErrors.push(error);
    const target = await render();
    check(target.texture.type === T.FloatType && target.width === width && target.height === height, 'Bad HDR target');
    renderer.readRenderTargetPixels(target, 0, 0, width, height, rgba);
    check(gl.getError() === gl.NO_ERROR, 'WebGL error after readback');
    frameMs.push(performance.now() - t);
    for (let s = 0, j = 0; s < rgba.length; s += 4, j += 3) {
      rgb[j] = rgba[s];
      rgb[j + 1] = rgba[s + 1];
      rgb[j + 2] = rgba[s + 2];
    }
    const response = await fetch('/frame/' + i, {method: 'POST', body: rgb});
    check(response.ok, 'PFM write failed');
    await response.text();
  }
  window.result = {gpu, revision: T.REVISION, frameMs, projectionErrors, spp, count, mode};
}

run().catch(e => {window.failure = String(e.stack || e);});
