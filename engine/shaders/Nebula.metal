#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// A nebula's image card (data::Nebula): a quad at its real place and size, facing the Sun, added
// to the HDR target. Its sRGB texture is read linear; scale turns it into light (photometry as the
// sky dome's, times the card's fade). It also hides part of the glow behind it (the sky dome, drawn
// before it; stars come after and are not dimmed) where it is bright, for contrast as in its
// photograph: not physical (glowing gas is mostly clear), up to `occlusion`.

struct NebulaOut {
    float4 position [[position]];
    float2 uv;
};

vertex NebulaOut nebulaVertex(uint vid [[vertex_id]], constant NebulaUniforms& u [[buffer(0)]]) {
    const float2 corner[6] = {{-1, -1}, {1, -1}, {-1, 1}, {-1, 1}, {1, -1}, {1, 1}};
    const float2 c = corner[vid];
    const float3 p = u.center.xyz + u.halfRight.xyz * c.x + u.halfUp.xyz * c.y;  // eye-relative
    NebulaOut o;
    o.position = u.viewProj * float4(p, 1.0);
    o.uv = float2(0.5 + 0.5 * c.x, 0.5 - 0.5 * c.y);  // row 0 at the top
    return o;
}

constexpr sampler kCard(filter::linear, mip_filter::linear, address::clamp_to_zero, max_anisotropy(8));

fragment half4 nebulaFragment(NebulaOut in [[stage_in]], constant NebulaUniforms& u [[buffer(0)]],
                              texture2d<half> card [[texture(0)]]) {
    const float3 t = float3(card.sample(kCard, in.uv).rgb);
    const float3 c = t * u.scale;
    // Opacity from the texel's perceived brightness (the image is normalised to its peak).
    const float lum = pow(max(dot(t, float3(0.2126, 0.7152, 0.0722)), 0.0), 1.0 / 2.2);
    const float a = u.occlusion * smoothstep(0.03, 0.35, lum);
    return half4(half3(min(c, 60000.0)), half(a));
}
