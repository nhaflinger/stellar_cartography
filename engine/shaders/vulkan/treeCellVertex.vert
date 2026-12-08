#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of treeCellVertex (Stars.metal): a cell of an unopened node's light grid as a point sprite,
// a Gaussian of its light out to 2.5 sigmas, or one pixel if it is smaller than that.
// data::StarTreeCell is 8 bytes, 2 words: cell | lum (half float) << 16, then r, g, b, pad.

VERTEX_BUFFER(kTreeBufPoints) readonly buffer Cells { uint cellWords[]; };
VERTEX_BUFFER(kTreeBufDraw) readonly buffer Draw { TreeGridDraw g; };
VERTEX_BUFFER(kTreeBufUniforms) readonly buffer Uniforms { TreeUniforms u; };

layout(location = 0) out vec3 vColor;    // peak light (the whole light if one pixel)
layout(location = 1) out float vSpread;  // sigmas from the centre to the sprite's edge (0: one flat pixel)

void main() {
    const uint i = (g.first + uint(gl_VertexIndex)) * 2u;
    const uint w0 = cellWords[i], w1 = cellWords[i + 1u];
    const uint cell = w0 & 0xFFFFu;
    const float lum = unpackHalf2x16(w0 >> 16).x;
    const uint n = u.gridSize;
    const uint ix = cell % n, iy = (cell / n) % n, iz = cell / (n * n);
    const vec3 c = vec3(g.originX, g.originY, g.originZ) + (vec3(ix, iy, iz) + 0.5) * g.edge;
    gl_Position = u.viewProj * vec4(c, 1.0);
    gl_PointSize = 1.0;
    vSpread = 0.0;
    vColor = vec3(0.0);
    const float flux1pc = g.flux * lum;
    if (gl_Position.w <= 0.0 || flux1pc <= 0.0) {
        gl_Position = kCulled;
        return;
    }
    const float d2 = max(dot(c, c), 1e-12);
    const vec3 rgb = vec3(bytes4(w1).rgb) / 255.0;
    const float sigmaPx = atan(g.sigma, sqrt(d2)) / u.pixelAngle;
    if (sigmaPx < 0.5) {
        vColor = min(rgb * (flux1pc / d2 * u.glowEnergy), 60000.0);
        return;
    }
    gl_PointSize = min(5.0 * sigmaPx, 511.0);
    vSpread = 0.5 * gl_PointSize / sigmaPx;
    const float peak = flux1pc / d2 * u.glowEnergy / (2.0 * M_PI_F * sigmaPx * sigmaPx * 0.9561);
    vColor = min(rgb * peak, 60000.0);
}
