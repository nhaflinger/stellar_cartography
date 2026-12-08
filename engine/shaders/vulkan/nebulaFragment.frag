#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of nebulaFragment (Nebula.metal): the card's light, and how much of the glow behind it the
// card hides where it is bright (not physical; for contrast as in its photograph).

FRAGMENT_BUFFER(0) readonly buffer Uniforms { NebulaUniforms u; };
FRAGMENT_TEXTURE(0) uniform texture2D card;

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

void main() {
    const vec3 t = texture(sampler2D(card, sCard), vUV).rgb;
    const vec3 c = t * u.scale;
    // Opacity from the texel's perceived brightness (the image is normalised to its peak).
    const float lum = pow(max(dot(t, vec3(0.2126, 0.7152, 0.0722)), 0.0), 1.0 / 2.2);
    const float a = u.occlusion * smoothstep(0.03, 0.35, lum);
    outColor = vec4(min(c, 60000.0), a);
}
