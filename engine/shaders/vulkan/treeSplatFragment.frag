#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of treeSplatFragment (Stars.metal).

layout(location = 0) in vec2 vQ;
layout(location = 1) in vec3 vColor;
layout(location = 0) out vec4 outColor;

void main() { outColor = vec4(vColor * exp(-0.5 * dot(vQ, vQ)), 0.0); }
