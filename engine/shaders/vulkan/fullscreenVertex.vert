#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of fullscreenVertex (Post.metal): one triangle covering the screen. The fragment shaders
// read their pixel from gl_FragCoord (origin top-left, as Metal's [[position]]).

void main() {
    const uint vid = uint(gl_VertexIndex);
    const vec2 uv = vec2(float((vid << 1) & 2u), float(vid & 2u));
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
