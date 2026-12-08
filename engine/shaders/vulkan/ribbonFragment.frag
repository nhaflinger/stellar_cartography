#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of ribbonFragment (Ribbon.metal): edge lines and chevrons drifting toward the destination.

FRAGMENT_BUFFER(kRibbonBufUniforms) readonly buffer Uniforms { RibbonUniforms un; };

layout(location = 0) in float vU;
layout(location = 1) in float vV;
layout(location = 2) in float vIntensity;
layout(location = 0) out vec4 outColor;

void main() {
    const float av = abs(vV);

    // Edges: a thin bright line, about 1.5 px wide, anti-aliased.
    const float fwv = max(fwidth(vV), 1e-6);
    const float edge = clamp(1.5 - (1.0 - av) / fwv, 0.0, 1.0);

    // Chevrons pointing toward the destination (tips lead at the centre), drifting that way.
    const float period = 2.4, band = 0.16;
    const float p = vU / period + av * 0.35 - un.time * 0.6;
    const float fwp = max(fwidth(p), 1e-6);
    const float ph = fract(p);
    float chevron = smoothstep(0.0, fwp, ph) * (1.0 - smoothstep(band - fwp, band, ph));
    chevron *= 1.0 - smoothstep(0.15, 0.4, fwp);  // fade out where they would alias
    chevron *= 1.0 - smoothstep(0.75, 0.95, av);  // keep clear of the edge lines

    const float a = vIntensity * (0.045 + 0.5 * edge + 0.2 * chevron);
    const vec3 lin = srgbToLinear(vec3(un.colorR, un.colorG, un.colorB));
    outColor = vec4(lin * min(1.0, 0.8 + 0.2 * vIntensity), clamp(a, 0.0, 0.92));
}
