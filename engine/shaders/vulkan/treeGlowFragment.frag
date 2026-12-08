#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of treeGlowFragment (Stars.metal).

layout(location = 0) in vec3 vColor;
layout(location = 0) out vec4 outColor;

void main() { outColor = vec4(vColor, 0.0); }
