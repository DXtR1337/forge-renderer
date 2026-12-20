// SPDX-License-Identifier: MIT
// One WebGL2 renderer for the pinhole Meridian benchmark. Output is bottom-up linear RGB32F.
import * as T from 'three';
import {parse, shape, aim, material, illuminate} from './scene.js';
import { FullScreenQuad } from 'three/examples/jsm/postprocessing/Pass.js';

const settings = new URLSearchParams(location.search);
const mode = settings.get('mode');
const spp = Number(settings.get('spp'));
const count = Number(settings.get('frames'));
const width = 512, height = 288;
const traced = mode === 'path';
const hybrid = mode === 'hybrid';
const raster = !traced;
const check = (v, msg) => { if (!v) throw new Error(msg); };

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
    if (!hybrid) r.shadowMap.needsUpdate = true;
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
  shape(input.fixed, mats, scene, false, raster);
  const update = shape(input.poses[0].moving, mats, scene, true, raster);
  illuminate(scene, input.poses[0].stage, raster);
  let lighting;
  if (hybrid) {
    const {installLighting, unpackCache} = await import('../../examples/hybrid/lighting.js');
    const data = await (await fetch('/cache')).arrayBuffer();
    lighting = installLighting(renderer, scene, mats, unpackCache(data), scene.background);
  }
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
    if (lighting) lighting.prepare(camera, width, height);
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
