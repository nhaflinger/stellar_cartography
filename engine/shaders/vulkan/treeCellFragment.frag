#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of treeCellFragment (Stars.metal).

layout(location = 0) in vec3 vColor;
layout(location = 1) in float vSpread;
layout(location = 0) out vec4 outColor;

void main() {
    const vec2 q = (gl_PointCoord * 2.0 - 1.0) * vSpread;
    outColor = vec4(vColor * exp(-0.5 * dot(q, q)), 0.0);
}
