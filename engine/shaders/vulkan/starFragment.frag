#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of starFragment (Stars.metal). Also the fragment stage of treeStarVertex.

layout(location = 0) in vec3 vColor;
layout(location = 0) out vec4 outColor;

void main() {
    const vec2 p = gl_PointCoord * 2.0 - 1.0;
    const float r2 = dot(p, p);
    if (r2 > 1.0) discard;
    // A tight Gaussian, a pixel or two across: the star's own image. All glow comes from bloom.
    const float a = exp(-r2 * 6.0) * (1.0 - smoothstep(0.7, 1.0, r2));
    outColor = vec4(vColor * a, 0.0);
}
