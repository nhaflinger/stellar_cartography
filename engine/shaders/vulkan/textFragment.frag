#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of textFragment (Text.metal).

FRAGMENT_TEXTURE(0) uniform texture2D atlas;

layout(location = 0) in vec2 vUV;
layout(location = 1) in vec4 vColor;
layout(location = 0) out vec4 outColor;

void main() {
    float coverage = texture(sampler2D(atlas, sLinearClamp), vUV).r;
    // Blending happens in linear space; lift coverage slightly so thin strokes keep their weight.
    coverage = pow(coverage, 0.8);
    outColor = vec4(vColor.rgb, vColor.a * coverage);
}
