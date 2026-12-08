#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of lineFragment (Lines.metal).

layout(location = 0) in vec4 vColor;
layout(location = 1) in float vAcross;
layout(location = 2) in float vHalfWidth;
layout(location = 0) out vec4 outColor;

void main() {
    // Coverage of a line of halfWidth at this pixel; thin lines fade instead of aliasing.
    float coverage = clamp(vHalfWidth + 0.5 - abs(vAcross), 0.0, 1.0);
    coverage *= min(vHalfWidth * 2.0, 1.0);
    outColor = vec4(vColor.rgb, vColor.a * coverage);
}
