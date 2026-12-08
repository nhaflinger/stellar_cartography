#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of lineVertex (Lines.metal): one instance per segment, 6 vertices each, as a screen-space
// quad. LineRenderer's Segment is 32 bytes, 8 words: a.xyz, b.xyz (camera-relative, parsecs),
// colour (sRGB-encoded rgb, linear alpha), width (pixels).

VERTEX_BUFFER(kLineBufSegments) readonly buffer Segments { uint words[]; };
VERTEX_BUFFER(kLineBufUniforms) readonly buffer Uniforms { LineUniforms u; };

layout(location = 0) out vec4 vColor;
layout(location = 1) out float vAcross;     // signed distance from the centre line, pixels
layout(location = 2) out float vHalfWidth;

const vec2 kCorners[6] = vec2[6](vec2(0, -1), vec2(1, -1), vec2(0, 1), vec2(1, -1), vec2(1, 1), vec2(0, 1));

void main() {
    const uint w = uint(gl_InstanceIndex) * 8u;
    const vec3 a = vec3(uintBitsToFloat(words[w]), uintBitsToFloat(words[w + 1u]), uintBitsToFloat(words[w + 2u]));
    const vec3 b = vec3(uintBitsToFloat(words[w + 3u]), uintBitsToFloat(words[w + 4u]), uintBitsToFloat(words[w + 5u]));
    const vec4 color = vec4(bytes4(words[w + 6u])) / 255.0;
    const float width = uintBitsToFloat(words[w + 7u]);

    vec4 ca = u.viewProj * vec4(a, 1.0);
    vec4 cb = u.viewProj * vec4(b, 1.0);

    // Clip against a plane just in front of the eye so segments crossing behind it stay correct.
    const float nearW = 1e-13;
    if (ca.w < nearW && cb.w < nearW) {
        gl_Position = kCulled;
        vColor = vec4(0.0);
        vAcross = 0.0;
        vHalfWidth = 0.0;
        return;
    }
    if (ca.w < nearW) ca = mix(ca, cb, (nearW - ca.w) / (cb.w - ca.w));
    if (cb.w < nearW) cb = mix(cb, ca, (nearW - cb.w) / (ca.w - cb.w));

    const vec2 halfVp = vec2(u.viewportWidth, u.viewportHeight) * 0.5;
    const vec2 sa = ca.xy / ca.w * halfVp;
    const vec2 sb = cb.xy / cb.w * halfVp;
    const vec2 d = sb - sa;
    const float len = length(d);
    const vec2 dir = len > 1e-4 ? d / len : vec2(1, 0);
    const vec2 normal = vec2(-dir.y, dir.x);

    const vec2 corner = kCorners[gl_VertexIndex];
    const float halfWidth = width * 0.5;
    const float extent = halfWidth + 1.0;  // one extra pixel for anti-aliasing
    vec4 c = corner.x < 0.5 ? ca : cb;
    const vec2 offsetPx = normal * corner.y * extent + dir * (corner.x < 0.5 ? -1.0 : 1.0) * 0.5;
    c.xy += offsetPx / halfVp * c.w;

    gl_Position = c;
    vColor = vec4(srgbToLinear(color.rgb), color.a);
    vAcross = corner.y * extent;
    vHalfWidth = halfWidth;
}
