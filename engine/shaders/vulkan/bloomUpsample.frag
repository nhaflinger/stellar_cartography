#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of bloomUpsample (Post.metal): 3x3 tent upsample, added (blend: additive) onto the next
// larger level.

FRAGMENT_TEXTURE(0) uniform texture2D src;
FRAGMENT_BUFFER(0) readonly buffer Uniforms { BloomUniforms u; };

layout(location = 0) out vec4 outColor;

vec3 tapRaw(vec2 uv) { return texture(sampler2D(src, sLinearClamp), uv).rgb; }

void main() {
    const vec2 uv = gl_FragCoord.xy / vec2(u.dstWidth, u.dstHeight);
    const vec2 t = vec2(u.srcTexelWidth, u.srcTexelHeight) * u.radius;
    vec3 r = tapRaw(uv) * 4.0;
    r += (tapRaw(uv + t * vec2(0, -1)) + tapRaw(uv + t * vec2(-1, 0)) +
          tapRaw(uv + t * vec2(1, 0)) + tapRaw(uv + t * vec2(0, 1))) * 2.0;
    r += tapRaw(uv + t * vec2(-1, -1)) + tapRaw(uv + t * vec2(1, -1)) +
         tapRaw(uv + t * vec2(-1, 1)) + tapRaw(uv + t * vec2(1, 1));
    outColor = vec4(min(r * (u.weight / 16.0), 60000.0), 1.0);
}
