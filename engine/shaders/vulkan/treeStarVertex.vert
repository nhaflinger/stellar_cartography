#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#include "TreePoint.glsl"

// Port of treeStarVertex (Stars.metal): the tree's stars bright enough to see, as points like the
// catalogue's (drawn with starFragment).

layout(location = 0) out vec3 vColor;

void main() {
    const TreePointEval e = evalTreePoint(uint(gl_VertexIndex));
    if (e.flux < u.fluxCutoff) {
        gl_Position = kCulled;
        gl_PointSize = 1.0;
        vColor = vec3(0.0);
        return;
    }
    const float intensity = e.flux <= SC_STAR_KNEE ? e.flux : SC_STAR_KNEE * (1.0 + log(e.flux / SC_STAR_KNEE));
    gl_Position = e.clip;
    gl_PointSize = u.pointSize;
    vColor = min(e.color * intensity, 60000.0);
}
