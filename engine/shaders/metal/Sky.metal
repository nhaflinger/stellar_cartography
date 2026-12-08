#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// The sky dome: the glow of the stars too faint for the catalogue (sky_dome.scsk), behind
// everything. Drawn with fullscreenVertex (Post.metal) into the HDR target, alpha 0 (the bloom
// pass reads alpha as resolved-disk coverage).

constexpr sampler kDome(filter::linear, mip_filter::linear, s_address::repeat, t_address::clamp_to_edge, max_anisotropy(8));

constexpr sampler kGlow(filter::linear, mip_filter::linear, address::clamp_to_edge);

fragment half4 skyFragment(float4 pos [[position]], constant SkyUniforms& u [[buffer(0)]],
                           texture2d<half> dome [[texture(0)]], texture2d<half> glow [[texture(1)]],
                           texture2d<half> glowPoints [[texture(2)]]) {
    const float2 uv = pos.xy / float2(u.viewportWidth, u.viewportHeight);  // origin top-left
    const float3 d = normalize(mix(mix(u.rayCorner[2].xyz, u.rayCorner[3].xyz, uv.x),
                                   mix(u.rayCorner[0].xyz, u.rayCorner[1].xyz, uv.x), uv.y));
    // Seen from the eye, the dome is a sphere of radius eye.w around the Sun (parallax for
    // travellers); from outside it, directions alone.
    const float3 e = u.eye.xyz;
    const float b = dot(e, d), c = dot(e, e) - u.eye.w * u.eye.w;
    const float3 g = c < 0.0 ? normalize(e + d * (-b + sqrt(b * b - c))) : d;

    const float l = atan2(g.y, g.x) * (0.5 / M_PI_F);
    const float2 tc = float2(fract(l), asin(clamp(g.z, -1.0, 1.0)) / M_PI_F + 0.5);
    // Mip selection across the l = 180 deg seam: take the derivative of whichever of two
    // longitude parametrisations is continuous here.
    const float u2 = fract(l + 0.5);
    const float2 dx = float2(abs(dfdx(tc.x)) < abs(dfdx(u2)) ? dfdx(tc.x) : dfdx(u2), dfdx(tc.y));
    const float2 dy = float2(abs(dfdy(tc.x)) < abs(dfdy(u2)) ? dfdy(tc.x) : dfdy(u2), dfdy(tc.y));
    const float4 t = float4(dome.sample(kDome, tc, gradient2d(dx, dy)));
    float3 col = t.rgb * u.starlight + t.a * u.emission.rgb * u.emission.w;  // faint stars + glowing hydrogen
    // The star tree's faint stars: their blobs and grids, and (smoothed by its mip level, as the
    // dome's texels averaged their stars) the faint points of the nodes it opened.
    if (u.glowToTexel > 0.0)
        col += float3(glow.sample(kGlow, uv).rgb + glowPoints.sample(kGlow, uv, level(u.glowLevel)).rgb) * u.glowToTexel;
    // The photographic look: a contrast stretch on brightness (hue kept), then the gain.
    const float L = max(max(col.r, col.g), col.b);
    if (u.contrast != 1.0 && L > 0.0) col *= pow(L / u.contrastRef, u.contrast - 1.0);
    col *= u.gain;

    const float peak = max(max(col.r, col.g), col.b);
    const float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
    col = max(mix(float3(luma), col, u.saturation), 0.0);
    col *= peak / max(max(max(col.r, col.g), col.b), 1e-12);
    return half4(half3(min(col * u.scale, 60000.0)), 0.0h);
}
