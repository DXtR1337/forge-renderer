// SPDX-License-Identifier: MIT
// Forge irradiance probes plus a camera-dependent reflection of the current mechanism.
import * as T from 'three';

export function unpackCache(bytes) {
  const [signature, nx, ny, nz, w, h] = new Uint32Array(bytes, 0, 8);
  const corners = new Float32Array(bytes, 32, 6);
  const fieldLength = nx * ny * nz * 9 * 4;
  if (signature !== 0x46474931 || w !== h * 2 || !w || Math.min(nx, ny, nz) < 2 ||
      Math.max(nx, ny, nz) > 64 || w > 4096 || 56 + 2 * fieldLength + 4 * w * h !== bytes.byteLength) {
    throw new Error('Invalid Forge light cache');
  }
  const sh = new T.Data3DTexture(new Uint16Array(bytes, 56, fieldLength), nx, ny, nz * 9);
  sh.format = T.RGBAFormat;
  sh.type = T.HalfFloatType;
  sh.minFilter = sh.magFilter = T.LinearFilter;
  sh.needsUpdate = true;
  const encoded = new Uint8Array(bytes, 56 + 2 * fieldLength);
  const values = new Uint16Array(w * h * 4);
  for (let i = 0; i < values.length; i += 4) {
    const scale = 2 ** (encoded[i + 3] - 128) / 255;
    for (let c = 0; c < 3; c++) values[i + c] = T.DataUtils.toHalfFloat(encoded[i + c] * scale);
    values[i + 3] = 0x3c00;
  }
  const env = new T.DataTexture(values, w, h, T.RGBAFormat, T.HalfFloatType);
  env.colorSpace = T.LinearSRGBColorSpace;
  env.mapping = T.EquirectangularReflectionMapping;
  env.minFilter = env.magFilter = T.LinearFilter;
  env.needsUpdate = true;
  return {env, sh, dimensions: new T.Vector3(nx, ny, nz),
    lo: new T.Vector3().fromArray(corners), hi: new T.Vector3().fromArray(corners, 3)};
}

const lookup = /* glsl */ `
  varying vec3 forgePosition;
  uniform highp sampler3D forgeGrid;
  uniform vec3 forgeLo, forgeHi, forgeSize, forgeSky;
  uniform float forgeBounce;
  vec3 coefficient(vec3 uv, float k) {
    return texture(forgeGrid, vec3(uv.xy, (uv.z + k) / 9.)).rgb;
  }
  vec3 bounced(vec3 p, vec3 n) {
    vec3 f = clamp((p - forgeLo) / (forgeHi - forgeLo), vec3(0.), vec3(1.));
    vec3 uv = (.5 + (forgeSize - 1.) * f) / forgeSize;
    vec3 e = coefficient(uv, 0.) +
      sqrt(3.) * (n.x * coefficient(uv, 1.) + n.y * coefficient(uv, 2.) + n.z * coefficient(uv, 3.)) +
      sqrt(15.) * (n.x*n.y * coefficient(uv, 4.) + n.y*n.z * coefficient(uv, 5.) + n.x*n.z * coefficient(uv, 6.)) +
      sqrt(15./4.) * (n.x*n.x - n.y*n.y) * coefficient(uv, 7.) +
      sqrt(5./4.) * (3.*n.z*n.z - 1.) * coefficient(uv, 8.);
    return max(vec3(0.), e);
  }
`;

const mirrorUniforms = /* glsl */ `
  uniform sampler2D forgeMirror;
  uniform mat4 forgeReflectionVP;
  uniform float forgeLive;
`;

const floorSpecular = /* glsl */ `
  vec4 projected = forgeReflectionVP * vec4(forgePosition, 1.);
  vec2 mirrorUV = projected.xy / max(projected.w, .001) * .5 + .5;
  float edge = min(min(mirrorUV.x, 1.-mirrorUV.x), min(mirrorUV.y, 1.-mirrorUV.y));
  float fade = smoothstep(0., .028, edge) * step(.9, worldN.z) * forgeLive;
  float width = clamp(material.roughness * 8. + length(vViewPosition) * .075, .5, 5.);
  vec3 live = textureLod(forgeMirror, mirrorUV, width).rgb;
  studioRadiance = mix(studioRadiance, live, fade);
`;

function substitute(text, from, to) {
  if (!text.includes(from)) throw new Error('Unexpected three.js shader chunk: ' + from);
  return text.replace(from, to);
}

export function installLighting(renderer, scene, materials, cache, sky) {
  if (T.REVISION !== '187') throw new Error('Build with the pinned three.js revision');
  const floor = scene.children.find(o => o.isMesh && o.userData.index === 7 && !o.userData.moving);
  if (!floor) throw new Error('Expected the Meridian floor');
  const counts = cache.dimensions;
  if (renderer.getContext().getParameter(renderer.getContext().MAX_3D_TEXTURE_SIZE) < 9 * counts.z) {
    throw new Error('3D texture limit too small');
  }
  const mirror = new T.WebGLRenderTarget(1, 1, {
    type: T.HalfFloatType, minFilter: T.LinearMipmapLinearFilter, generateMipmaps: true
  });
  const lens = new T.PerspectiveCamera();
  const view = new T.Matrix4();
  const uniforms = {
    forgeGrid: {value: cache.sh}, forgeLo: {value: cache.lo}, forgeHi: {value: cache.hi},
    forgeSize: {value: counts}, forgeSky: {value: sky}, forgeBounce: {value: 1},
    forgeMirror: {value: mirror.texture}, forgeReflectionVP: {value: view}, forgeLive: {value: 1},
  };
  scene.environment = cache.env;
  for (const mat of materials) {
    const bottom = floor.material === mat;
    mat.customProgramCacheKey = () => bottom ? 'forgeFloor' : 'forgeField';
    mat.onBeforeCompile = shader => {
      Object.assign(shader.uniforms, uniforms);
      shader.vertexShader = 'varying vec3 forgePosition;\n' +
        substitute(shader.vertexShader, '#include <project_vertex>',
          '#include <project_vertex>\nforgePosition = (modelMatrix * vec4(transformed, 1.)).xyz;');
      const maps = T.ShaderChunk.lights_fragment_maps;
      const diffuse = substitute(maps, 'iblIrradiance += getIBLIrradiance( geometryNormal );',
        'iblIrradiance += PI * (forgeSky + forgeBounce * bounced(forgePosition, worldN));');
      const glossy = substitute(diffuse, 'radiance += iblRadiance;',
        'vec3 studioRadiance = mix(forgeSky, iblRadiance, forgeBounce);\n' +
        (bottom ? floorSpecular : '') + '\nradiance += studioRadiance;');
      shader.fragmentShader = lookup + (bottom ? mirrorUniforms : '') +
        substitute(shader.fragmentShader, '#include <lights_fragment_maps>',
          'vec3 worldN = transformNormalByInverseViewMatrix(geometryNormal, viewMatrix);\n' + glossy);
    };
    mat.needsUpdate = true;
  }

  const dir = new T.Vector3(), up = new T.Vector3(), target = new T.Vector3();
  renderer.shadowMap.enabled = true;
  renderer.shadowMap.type = T.PCFShadowMap;
  renderer.shadowMap.autoUpdate = false;
  function reflect(camera, width, height) {
    // The top of the floor box is z = -0.001. All remaining geometry lies above it.
    const z = -.001;
    mirror.setSize(Math.ceil(width * .75), Math.ceil(height * .75));
    lens.position.copy(camera.position);
    lens.position.z = 2 * z - lens.position.z;
    camera.getWorldDirection(dir);
    dir.z *= -1;
    up.set(0, 1, 0).applyQuaternion(camera.quaternion);
    up.z *= -1;
    lens.up.copy(up);
    lens.lookAt(target.copy(lens.position).add(dir));
    lens.projectionMatrix.copy(camera.projectionMatrix);
    lens.projectionMatrixInverse.copy(camera.projectionMatrixInverse);
    lens.updateMatrixWorld(true);
    view.multiplyMatrices(lens.projectionMatrix, lens.matrixWorldInverse);
    const previous = renderer.getRenderTarget();
    floor.visible = false;
    try {
      renderer.setRenderTarget(mirror);
      renderer.render(scene, lens);
    } finally {
      floor.visible = true;
      renderer.setRenderTarget(previous);
    }
  }
  return {
    prepare(camera, w, h, options = {}) {
      uniforms.forgeBounce.value = options.bounce === false ? 0 : 1;
      uniforms.forgeLive.value = options.live === false ? 0 : 1;
      renderer.shadowMap.needsUpdate = true;
      if (uniforms.forgeLive.value) reflect(camera, w, h);
    },
    dispose() {
      mirror.dispose();
      cache.sh.dispose();
      cache.env.dispose();
    }
  };
}
