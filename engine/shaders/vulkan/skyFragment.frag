#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of skyFragment (Sky.metal): the sky dome, the glow of the stars too faint for the
// catalogue, behind everything; alpha 0 (the bloom pass reads alpha as resolved-disk coverage).

FRAGMENT_BUFFER(0) readonly buffer Uniforms { SkyUniforms u; };
FRAGMENT_TEXTURE(0) uniform texture2D dome;
FRAGMENT_TEXTURE(1) uniform texture2D glow;
FRAGMENT_TEXTURE(2) uniform texture2D glowPoints;

layout(location = 0) out vec4 outColor;

void main() {
    const vec2 uv = gl_FragCoord.xy / vec2(u.viewportWidth, u.viewportHeight);  // origin top-left
    const vec3 d = normalize(mix(mix(u.rayCorner[2].xyz, u.rayCorner[3].xyz, uv.x),
                                 mix(u.rayCorner[0].xyz, u.rayCorner[1].xyz, uv.x), uv.y));
    // Seen from the eye, the dome is a sphere of radius eye.w around the Sun (parallax for
    // travellers); from outside it, directions alone.
    const vec3 e = u.eye.xyz;
    const float b = dot(e, d), c = dot(e, e) - u.eye.w * u.eye.w;
    const vec3 g = c < 0.0 ? normalize(e + d * (-b + sqrt(b * b - c))) : d;

    const float l = atan(g.y, g.x) * (0.5 / M_PI_F);
    const vec2 tc = vec2(fract(l), asin(clamp(g.z, -1.0, 1.0)) / M_PI_F + 0.5);
    // Mip selection across the l = 180 deg seam: take the derivative of whichever of two
    // longitude parametrisations is continuous here.
    const float u2 = fract(l + 0.5);
    const vec2 dx = vec2(abs(dFdx(tc.x)) < abs(dFdx(u2)) ? dFdx(tc.x) : dFdx(u2), dFdx(tc.y));
    const vec2 dy = vec2(abs(dFdy(tc.x)) < abs(dFdy(u2)) ? dFdy(tc.x) : dFdy(u2), dFdy(tc.y));
    const vec4 t = textureGrad(sampler2D(dome, sDome), tc, dx, dy);
    vec3 col = t.rgb * u.starlight + t.a * u.emission.rgb * u.emission.w;  // faint stars + glowing hydrogen
    // The star tree's faint stars: their blobs and grids, and (smoothed by its mip level) the
    // faint points of the nodes it opened.
    if (u.glowToTexel > 0.0)
        col += (texture(sampler2D(glow, sLinearMipClamp), uv).rgb +
                textureLod(sampler2D(glowPoints, sLinearMipClamp), uv, u.glowLevel).rgb) * u.glowToTexel;
    // The photographic look: a contrast stretch on brightness (hue kept), then the gain.
    const float L = max(max(col.r, col.g), col.b);
    if (u.contrast != 1.0 && L > 0.0) col *= pow(L / u.contrastRef, u.contrast - 1.0);
    col *= u.gain;

    const float peak = max(max(col.r, col.g), col.b);
    const float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = max(mix(vec3(luma), col, u.saturation), 0.0);
    col *= peak / max(max(max(col.r, col.g), col.b), 1e-12);
    outColor = vec4(min(col * u.scale, 60000.0), 0.0);
}
