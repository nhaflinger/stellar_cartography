#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of ribbonVertex (Ribbon.metal). FlightRibbon::Vertex is 24 bytes, 6 floats: pos.xyz
// (camera-relative), u (along, in ribbon widths), v (across, -1..1), intensity.

VERTEX_BUFFER(kRibbonBufVertices) readonly buffer Vertices { float verts[]; };
VERTEX_BUFFER(kRibbonBufUniforms) readonly buffer Uniforms { RibbonUniforms un; };

layout(location = 0) out float vU;
layout(location = 1) out float vV;
layout(location = 2) out float vIntensity;

void main() {
    const uint i = uint(gl_VertexIndex) * 6u;
    gl_Position = un.viewProj * vec4(verts[i], verts[i + 1u], verts[i + 2u], 1.0);
    vU = verts[i + 3u];
    vV = verts[i + 4u];
    vIntensity = verts[i + 5u];
}
