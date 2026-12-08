#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of planetVertex (Planet.metal): a square facing the eye, big enough to hold the body's
// outline and rings, or the whole screen when the eye is within the body's reach.

VERTEX_BUFFER(kPlanetBufInstance) readonly buffer Instance { PlanetInstance p; };
VERTEX_BUFFER(kPlanetBufUniforms) readonly buffer Uniforms { PlanetUniforms u; };

layout(location = 0) out vec3 vRay;  // eye -> this point (radii); not normalised

void main() {
    const int vid = gl_VertexIndex;
    const vec2 corner = vec2((vid == 1 || vid == 4 || vid == 5) ? 1.0 : -1.0, (vid == 2 || vid == 3 || vid == 5) ? 1.0 : -1.0);
    if ((uint(p.axisZ.w) & kPlanetFullscreen) != 0u) {
        const uint k = (corner.x > 0.0 ? 1u : 0u) + (corner.y > 0.0 ? 2u : 0u);
        gl_Position = vec4(corner, 0.5, 1.0);
        vRay = u.rayCorner[k].xyz;
        return;
    }
    const vec3 C = p.center.xyz;
    const vec3 n = normalize(C);
    const vec3 up = abs(n.z) < 0.99 ? vec3(0, 0, 1) : vec3(1, 0, 0);
    const vec3 e1 = normalize(cross(n, up)), e2 = cross(e1, n);
    const vec3 world = C + (e1 * corner.x + e2 * corner.y) * p.axisX.w;
    gl_Position = u.viewProj * vec4(world * p.center.w, 1.0);
    vRay = world;
}
