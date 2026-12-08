#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of nebulaVertex (Nebula.metal): a nebula's image card, a quad at its real place and size.

VERTEX_BUFFER(0) readonly buffer Uniforms { NebulaUniforms u; };

layout(location = 0) out vec2 vUV;

const vec2 kCorners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(-1, 1), vec2(-1, 1), vec2(1, -1), vec2(1, 1));

void main() {
    const vec2 c = kCorners[gl_VertexIndex];
    const vec3 p = u.center.xyz + u.halfRight.xyz * c.x + u.halfUp.xyz * c.y;  // eye-relative
    gl_Position = u.viewProj * vec4(p, 1.0);
    vUV = vec2(0.5 + 0.5 * c.x, 0.5 - 0.5 * c.y);  // row 0 at the top
}
