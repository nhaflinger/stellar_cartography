#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#include "TreePoint.glsl"

// Port of treeGlowVertex (Stars.metal): the tree's fainter stars as single pixels of the glow
// target, each holding the star's light.

layout(location = 0) out vec3 vColor;

void main() {
    const TreePointEval e = evalTreePoint(dr.first + uint(gl_VertexIndex) * dr.stride);
    gl_PointSize = 1.0;
    if (e.flux >= u.fluxCutoff) {
        gl_Position = kCulled;
        vColor = vec3(0.0);
        return;
    }
    gl_Position = e.clip;
    vColor = e.color * (e.flux * u.glowEnergy * float(dr.stride));
}
