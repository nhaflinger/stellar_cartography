#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of tonemapFragment (Post.metal): bloom added, exposure, then the tone curve on luminance
// with a path to white for the brightest channel (see Post.metal for the reasoning).

FRAGMENT_TEXTURE(0) uniform texture2D hdr;
FRAGMENT_TEXTURE(1) uniform texture2D bloom;
FRAGMENT_BUFFER(0) readonly buffer Uniforms { TonemapUniforms u; };

layout(location = 0) out vec4 outColor;

// Linear below the knee, then an exponential shoulder with matching slope, reaching 1 asymptotically.
float toneCurve(float x, float knee) {
    return x < knee ? x : knee + (1.0 - knee) * (1.0 - exp(-(x - knee) / (1.0 - knee)));
}

void main() {
    const vec4 h = texelFetch(sampler2D(hdr, sLinearClamp), ivec2(gl_FragCoord.xy), 0);
    vec3 c = h.rgb;
    if (u.bloomStrength > 0.0) {
        const vec2 uv = gl_FragCoord.xy / vec2(u.outputWidth, u.outputHeight);
        // Mostly held off a resolved disk (alpha = its coverage).
        c += u.bloomStrength * (1.0 - 0.85 * h.a) * texture(sampler2D(bloom, sLinearClamp), uv).rgb;
    }
    c *= u.exposure;
    const float L = dot(c, vec3(0.2126, 0.7152, 0.0722));
    if (L <= 0.0) {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    const float M = max(c.r, max(c.g, c.b));
    // The channel curve's higher knee keeps colours saturated until they are really bright.
    const float Ld = toneCurve(L, 0.45), Md = toneCurve(M, 0.8);
    vec3 d = c * (Ld / L);
    const float dm = M * (Ld / L);  // d's brightest channel; Md >= Ld always
    if (dm > Md) d = mix(d, vec3(Ld), (dm - Md) / max(dm - Ld, 1e-6));
    outColor = vec4(saturate(d), 1.0);
}
