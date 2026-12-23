// SPDX-License-Identifier: MIT
layout(location = 8) uniform vec4 sensor;
layout(location = 9) uniform vec4 volumeLow;
layout(location = 10) uniform vec4 volumeSpan;
layout(binding = 12) uniform sampler2DArray irradiance;
layout(binding = 13) uniform sampler2D visibility;
vec4 visibleFace = vec4(0);

Hit primaryHit() {
    Hit h = Hit(INF, -1, false, vec2(0));
    if (visibleFace.z != 0.) {
        h.i = int(abs(visibleFace.z)) - 1;
        h.dyn = visibleFace.z < 0.;
        h.uv = visibleFace.xy;
        h.t = visibleFace.w;
    }
    return h;
}

vec3 atLayer(vec2 uv, float k, vec4 n) {
    return vec3(dot(n, textureLod(irradiance, vec3(uv, 3. * k), 0.)),
                dot(n, textureLod(irradiance, vec3(uv, 3. * k + 1.), 0.)),
                dot(n, textureLod(irradiance, vec3(uv, 3. * k + 2.), 0.)));
}

vec3 bounceLight(vec3 p, vec3 n) {
    vec3 size = vec3(textureSize(irradiance, 0));
    size.z /= 3.;
    vec3 coord = (p - volumeLow.xyz) / volumeSpan.xyz * (size - 1.) + .20 * n;
    coord = clamp(coord, vec3(0.), size - 1.);
    vec2 uv = (coord.xy + .5) / size.xy;
    vec4 normal = vec4(1., n);
    vec3 a = atLayer(uv, floor(coord.z), normal);
    vec3 b = atLayer(uv, ceil(coord.z), normal);
    return max(vec3(0), mix(a, b, fract(coord.z)));
}
