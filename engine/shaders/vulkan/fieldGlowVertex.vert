#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#include "StarRecord.glsl"

// Port of fieldGlowVertex (Stars.metal): the stars fainter than faintFlux as single pixels of the
// star tree's faint-point glow target.

VERTEX_BUFFER(kStarBufUniforms) readonly buffer Uniforms { StarUniforms u; };

layout(location = 0) out vec3 vColor;

void main() {
    const StarRecord s = loadStar((uint(gl_VertexIndex) - u.recordBase) * u.glowStride);
    precise vec3 rel = (s.position - u.cameraPos.xyz) - u.cameraPosLow.xyz;
    const float d = max(length(rel), 1e-14);
    const float m = s.absMag + 5.0 * log10(d) - 5.0;
    const float flux = exp2(-1.32877124 * (m - u.magReference)) * u.exposure;
    gl_PointSize = 1.0;
    gl_Position = kCulled;
    vColor = vec3(0.0);
    if (flux >= u.faintFlux || (s.rgbFlags.a & SC_FLAG_BODY) != 0u) return;
    vec3 c = srgbToLinear(vec3(s.rgbFlags.rgb) / 255.0);
    const float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = max(mix(vec3(luma), c, u.glowSaturation), 0.0);
    c /= max(max(c.r, c.g), max(c.b, 1e-4));
    gl_Position = u.viewProj * vec4(rel, 1.0);
    vColor = min(c * (flux * u.glowEnergy * float(u.glowStride)), 60000.0);
}
