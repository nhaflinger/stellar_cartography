#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of bodyMeshVertex (Planet.metal): a shape model's vertex, in body axes and the body's radii,
// with depth as the eye distance across the body inside its slice of the depth range.

VERTEX_BUFFER(kPlanetBufMesh) readonly buffer Mesh { BodyMeshVertex verts[]; };
VERTEX_BUFFER(kPlanetBufInstance) readonly buffer Instance { PlanetInstance p; };
VERTEX_BUFFER(kPlanetBufUniforms) readonly buffer Uniforms { PlanetUniforms u; };

layout(location = 0) out vec3 vRay;     // eye -> this point (radii)
layout(location = 1) out vec3 vNormal;  // world axes
layout(location = 2) out vec3 vBody;    // body-fixed position (radii)

void main() {
    const BodyMeshVertex v = verts[gl_VertexIndex];
    const vec3 pb = vec3(v.px, v.py, v.pz), nb = vec3(v.nx, v.ny, v.nz);
    const vec3 world = p.center.xyz + p.axisX.xyz * pb.x + p.axisY.xyz * pb.y + p.axisZ.xyz * pb.z;
    gl_Position = u.viewProj * vec4(world * p.center.w, 1.0);
    const float z = p.depth.x + p.depth.y * saturate((length(world) - p.depth.z) * p.depth.w);
    gl_Position.z = z * gl_Position.w;
    vRay = world;
    vNormal = p.axisX.xyz * nb.x + p.axisY.xyz * nb.y + p.axisZ.xyz * nb.z;
    vBody = pb;
}
