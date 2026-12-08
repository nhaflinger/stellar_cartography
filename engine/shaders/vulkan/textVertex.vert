#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of textVertex (Text.metal). TextRenderer's TextVertex is 20 bytes, 5 words: x, y (pixels,
// origin top-left, y down), u, v (atlas pixels), colour (sRGB-encoded rgb, linear alpha).

VERTEX_BUFFER(kTextBufVertices) readonly buffer Vertices { uint words[]; };
VERTEX_BUFFER(kTextBufUniforms) readonly buffer Uniforms { TextUniforms u; };

layout(location = 0) out vec2 vUV;
layout(location = 1) out vec4 vColor;

void main() {
    const uint w = uint(gl_VertexIndex) * 5u;
    const vec2 p = vec2(uintBitsToFloat(words[w]), uintBitsToFloat(words[w + 1u]));
    const vec2 uv = vec2(uintBitsToFloat(words[w + 2u]), uintBitsToFloat(words[w + 3u]));
    gl_Position = vec4(p.x / u.viewportWidth * 2.0 - 1.0, 1.0 - p.y / u.viewportHeight * 2.0, 0.0, 1.0);
    vUV = uv / vec2(u.atlasWidth, u.atlasHeight);
    const vec4 c = vec4(bytes4(words[w + 4u])) / 255.0;
    vColor = vec4(srgbToLinear(c.rgb), c.a);
}
