#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#include "StarRecord.glsl"

// Port of starVertex (Stars.metal).

VERTEX_BUFFER(kStarBufUniforms) readonly buffer Uniforms { StarUniforms u; };
VERTEX_BUFFER(kStarBufSuppress) readonly buffer Suppress { StarSuppressList sup; };

layout(location = 0) out vec3 vColor;  // linear, already scaled by intensity

void main() {
    const uint vid = uint(gl_VertexIndex);
    const StarRecord s = loadStar(vid - u.recordBase);

    // (pos - high) is exact when the camera is near the star; then subtract the low part.
    // precise: the compiler must not regroup it (Metal builds with -fno-fast-math for the same reason).
    precise vec3 rel = (s.position - u.cameraPos.xyz) - u.cameraPosLow.xyz;
    const float d = max(length(rel), 1e-14);
    float keep = 1.0;
    for (uint i = 0u; i < sup.count; ++i)
        if (sup.index[i] == vid) keep = sup.keep[i];
    const float m = s.absMag + 5.0 * log10(d) - 5.0;                         // apparent magnitude from the camera
    const float flux = exp2(-1.32877124 * (m - u.magReference)) * u.exposure;  // 10^(-0.4 (m - ref))

    if (flux < u.faintFlux) keep *= u.faintKeep;
    if (flux < u.fluxCutoff || keep <= 0.0) {
        gl_Position = kCulled;
        gl_PointSize = 1.0;
        vColor = vec3(0.0);
        return;
    }

    // Every star is the same small point; only its light differs (see Stars.metal).
    const float size = u.pointSizeMin;
    float intensity = flux <= SC_STAR_KNEE ? flux : SC_STAR_KNEE * (1.0 + log(flux / SC_STAR_KNEE));
    // Planets and moons shine by reflected light: their point stays under the bloom threshold.
    if ((s.rgbFlags.a & SC_FLAG_BODY) != 0u) intensity = min(intensity, SC_BODY_POINT_MAX);

    vec3 c = srgbToLinear(vec3(s.rgbFlags.rgb) / 255.0);
    const float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = max(mix(vec3(luma), c, u.saturation), 0.0);
    c /= max(max(c.r, c.g), max(c.b, 1e-4));
    if (u.tint > 0.0) c = vec3(0.2, 1.0, 0.35);

    gl_Position = u.viewProj * vec4(rel, 1.0);
    gl_PointSize = size;
    vColor = min(c * intensity * keep, 60000.0);  // keep: cross-fade to a resolved disk
}
