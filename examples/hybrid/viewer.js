// SPDX-License-Identifier: MIT
import * as T from 'three';
import {OrbitControls} from 'three/examples/jsm/controls/OrbitControls.js';
import {FullScreenQuad} from 'three/examples/jsm/postprocessing/Pass.js';
import {parse, shape, aim, material, illuminate} from '../../benchmarks/three/scene.js';
import {unpackCache, installLighting} from './lighting.js';
import {capture, withTrack} from './forge-camera.mjs';

const q = id => document.getElementById(id);
const pl = navigator.language.startsWith('pl');
const text = (en, pol) => pl ? pol : en;
const flag = id => q(id).getAttribute('aria-pressed') === 'true';

async function read(id) {
  const part = q(id);
  const bytes = Uint8Array.from(atob(part.textContent), c => c.charCodeAt(0));
  part.remove();
  const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('gzip'));
  return new Response(stream).arrayBuffer();
}

function animation(bytes, geometry) {
  const [signature, count, harmonics, period] = new Uint32Array(bytes, 0, 4);
  const n = count * 6;
  if (signature !== 0x464d4f31 || geometry.nv !== count || period !== 8 ||
      bytes.byteLength !== 16 + n * 4 + 2 * harmonics * (4 + n * 2)) {
    throw new Error('Bad motion stream');
  }
  const base = new Float32Array(bytes, 16, n);
  const temp = new Float32Array(n);
  const curves = [];
  let pos = 16 + n * 4;
  for (let i = 0; i < 2 * harmonics; i++) {
    const scale = new Float32Array(bytes, pos, 1)[0];
    const values = new Int16Array(bytes, pos + 4, n);
    const indices = [];
    for (let j = 0; j < n; j++) if (values[j]) indices.push(j);
    curves.push({scale, indices: Uint32Array.from(indices), data: Int16Array.from(indices, j => values[j])});
    pos += 4 + n * 2;
  }
  return time => {
    temp.set(base);
    const angle = 2 * Math.PI * time / period;
    for (let i = 0; i < curves.length; i++) {
      const {scale, indices, data} = curves[i];
      const phase = angle * (1 + (i >> 1));
      const weight = scale * (i % 2 ? Math.sin(phase) : Math.cos(phase));
      for (let j = 0; j < indices.length; j++) temp[indices[j]] += weight * data[j];
    }
    const v = geometry.v;
    for (let i = 0, k = 0; k < n; i += 8, k += 6) {
      v[i] = temp[k]; v[i+1] = temp[k+1]; v[i+2] = temp[k+2];
      const x = temp[k+3], y = temp[k+4], z = temp[k+5];
      const s = 1 / Math.sqrt(x*x + y*y + z*z);
      v[i+3] = x*s; v[i+4] = y*s; v[i+5] = z*s;
    }
  };
}

function develop(image) {
  return new FullScreenQuad(new T.ShaderMaterial({
    uniforms: {image: {value: image}},
    depthTest: false, depthWrite: false,
    vertexShader: `varying vec2 vUv;
    void main(){vUv = uv;gl_Position = vec4(position.xy,0.,1.);}`,
    fragmentShader: `uniform sampler2D image;
    varying vec2 vUv;
    void main(){
      vec3 x = textureLod(image,vUv,0.).rgb;
      vec3 bloom = vec3(0.);
      for(int i=1;i<=5;i++){
        vec3 s=textureLod(image,vUv,float(i)+.55).rgb;
        bloom+=s*smoothstep(.03,1.1,max(s.r,max(s.g,s.b)));
      }
      vec2 q = vUv-.5;
      x=max(vec3(0.),(x+.063*bloom)*1.13*(1.-.56*dot(q,q)));
      x=clamp(x*(2.51*x+.03)/(x*(2.43*x+.59)+.14),0.,1.);
      gl_FragColor=vec4(x,1.);
      #include <colorspace_fragment>
    }`
  }));
}

async function start() {
  if (pl) {
    document.documentElement.lang = 'pl';
    document.querySelector('#bounce span').textContent = 'Światło odbite';
    document.querySelector('#mirror span').textContent = 'Odbicie w podłodze';
    q('home').textContent = 'Reset kamery';
    q('seek').setAttribute('aria-label','Czas animacji');
    q('quality').setAttribute('aria-label','Liczba pikseli');
    q('quality').lastElementChild.textContent = 'Natywna';
    q('about').textContent = 'Sterowanie';
    q('close').textContent = 'Zamknij';
    q('guide').textContent = 'Obróć scenę przeciągnięciem. Użyj kółka myszy lub dwóch palców, żeby przybliżyć obraz. Spacja zatrzymuje mechanizm. Przesuń suwak, żeby wybrać chwilę z ośmiu sekund animacji.';
    q('tech').textContent = 'Forge obliczył oświetlenie nieruchomej pracowni. Three.js rysuje poruszający się mechanizm, cienie i odbicie. Klawisz G przełącza światło odbite. R przełącza odbicie w podłodze.';
    q('exportGuide').textContent = 'Przycisk ↓ .forge zapisuje bieżącą pozę i kamerę. Wyrenderuj plik w proporcjach obrazu z ekranu. Silnik C++ obliczy oświetlenie od nowa.';
  }
  const [raw, cache, motion] = await Promise.all(['scene','light','loop'].map(read));
  const input = parse(raw, 1);
  const pose = input.poses[0];
  const sample = animation(motion, pose.moving);
  const renderer = new T.WebGLRenderer({powerPreference:'high-performance', antialias:false});
  const gl = renderer.getContext();
  if (!gl.getExtension('EXT_color_buffer_float')) throw new Error('WebGL 2 with floating-point targets required');
  q('display').appendChild(renderer.domElement);
  renderer.domElement.tabIndex = 0;
  renderer.domElement.setAttribute('aria-label', text('Orbit Meridian','Obróć model Meridian'));
  const world = new T.Scene();
  const camera = new T.PerspectiveCamera(42,1,.025,120);
  camera.up.set(0,0,1);
  const mats = input.materials.map(material);
  shape(input.fixed, mats, world, false);
  const update = shape(pose.moving, mats, world, true);
  illuminate(world, pose.stage);
  const light = installLighting(renderer, world, mats, unpackCache(cache), world.background);
  const controls = new OrbitControls(camera, renderer.domElement);
  controls.enablePan = false;
  // Keep the lens on the audience side of the workshop columns.
  controls.minAzimuthAngle = -1.10;
  controls.maxAzimuthAngle = 1.10;
  controls.minPolarAngle = .32;
  controls.maxPolarAngle = Math.PI / 2 + .08;
  controls.minDistance = 2.45;
  controls.maxDistance = 9;
  controls.enableDamping = true;
  controls.dampingFactor = .12;
  const frame = new T.WebGLRenderTarget(1,1,{
    type:T.HalfFloatType, minFilter:T.LinearMipmapLinearFilter, generateMipmaps:true,
    samples:Math.min(4, gl.getParameter(gl.MAX_SAMPLES))
  });
  const post = develop(frame.texture);
  // No continuous GPU work until the visitor starts the clock.
  let dirty = true, playing = false;
  let pending = false, previous = 0, time = 95/24, lastPose = -1;
  let width = 0, height = 0, stamp = 0, shots = 0, fps = 0;
  function request() {
    if (!pending && !document.hidden) {
      pending = true;
      requestAnimationFrame(step);
    }
  }
  const mark = () => { dirty = true; request(); };
  controls.addEventListener('change', mark);
  function resize() {
    const w = Math.max(1,innerWidth), h = Math.max(1,innerHeight);
    const budget = +q('quality').value * 1e6;
    const dpr = Math.min(devicePixelRatio, budget ? Math.sqrt(budget/(w*h)) : Infinity,
      gl.getParameter(gl.MAX_TEXTURE_SIZE) / Math.max(w,h));
    width = Math.max(2, 2*Math.round(w*dpr/2)); height = Math.max(2,2*Math.round(h*dpr/2));
    renderer.setSize(width,height,false);
    frame.setSize(width,height);
    camera.aspect = width/height;
    // Keep the entire mechanism in view on both portrait and landscape screens.
    const film = 36 / pose.stage[3];
    camera.fov = 2*Math.atan(Math.max(.39*film / camera.aspect, .356)) * 180/Math.PI;
    camera.updateProjectionMatrix();
    mark();
  }
  function home() {
    aim(camera, pose.stage, width, height);
    controls.target.set(0,0,1.410);
    controls.update();
    resize();
  }
  function status() {
    q('motion').setAttribute('aria-pressed',String(playing));
    q('motion').textContent = playing ? text('Pause','Pauza') : text('Play','Start');
    q('facts').textContent = width+' × '+height+(playing && fps?'  ·  '+fps+' fps':'');
  }
  function step(now) {
    pending = false;
    if (playing && previous) time = (time + Math.min(.09, (now-previous)/1000)) % 8;
    previous = now;
    controls.update();
    if (lastPose !== time) {
      sample(time);
      update(pose.moving);
      lastPose = time;
      q('seek').value = Math.round(time*1000);
      q('clock').textContent = time.toFixed(2)+' / 8 s';
      mark();
    }
    if (dirty) {
      camera.updateMatrixWorld(true);
      light.prepare(camera, width, height, {bounce:flag('bounce'),live:flag('mirror')});
      renderer.setRenderTarget(frame);
      renderer.render(world, camera);
      renderer.setRenderTarget(null);
      post.render(renderer);
      dirty = false;
      shots++;
      if (now-stamp >= 900) {
        fps = Math.round(1000*shots/(now-stamp));
        stamp = now;
        shots = 0;
      }
      status();
    }
    if (playing) request();
  }
  function save() {
    if (lastPose < 0) return;
    playing = false;
    status();
    const track = capture(camera, {width, height, focus:camera.position.distanceTo(controls.target)});
    pose.stage[32] = lastPose;
    const shot = withTrack(new Uint8Array(raw), [track]);
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([shot], {type:'application/octet-stream'}));
    a.download = 'meridian-'+width+'x'+height+'-'+Math.round(lastPose*1000)+'ms.forge';
    a.click();
    setTimeout(()=>URL.revokeObjectURL(a.href), 30000);
  }
  addEventListener('resize',resize);
  document.addEventListener('visibilitychange',()=>{previous=0;stamp=performance.now();shots=0;mark()});
  q('quality').onchange = resize;
  q('home').onclick = home;
  q('motion').onclick = () => { playing=!playing;previous=0;stamp=performance.now();shots=0;mark(); };
  q('save').onclick = save;
  q('seek').oninput = () => {playing=false;time=+q('seek').value/1000;mark()};
  q('about').onclick = () => q('help').showModal();
  for (const id of ['bounce','mirror']) q(id).onclick = () => {
    q(id).setAttribute('aria-pressed',String(!flag(id)));mark();
  };
  addEventListener('keydown',e=>{
    if (e.altKey || e.ctrlKey || e.metaKey || e.repeat || q('help').open) return;
    if (e.code==='KeyG') q('bounce').click();
    if (e.code==='KeyR') q('mirror').click();
    if (e.code==='Space' && !e.target.matches('input,button,select')){
      e.preventDefault();q('motion').click();
    }
  });
  renderer.domElement.addEventListener('dblclick', home);
  renderer.domElement.addEventListener('webglcontextrestored', mark);
  resize();
  home();
  q('status').hidden = true;
  request();
}
start().catch(e=>{q('status').hidden=false;q('status').textContent=e.message;console.error(e)});
