#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// Full-screen passes: bloom down/upsampling and the final tone map.

struct FullscreenOut {
    float4 position [[position]];
};

vertex FullscreenOut fullscreenVertex(uint vid [[vertex_id]]) {
    float2 uv = float2((vid << 1) & 2, vid & 2);
    FullscreenOut o;
    o.position = float4(uv * 2.0 - 1.0, 0.0, 1.0);
    return o;
}

constexpr sampler kLinearClamp(filter::linear, address::clamp_to_edge);

static float3 tapRaw(texture2d<half> t, float2 uv) { return float3(t.sample(kLinearClamp, uv).rgb); }

// Optionally clamp luminance per tap, so a single extremely bright pixel cannot flood the bloom.
// Only the part of a pixel's luminance above `threshold` feeds the glow (hue kept), so the
// thousands of faint stars do not add up to a haze; and optionally clamp it.
static float3 clampLum(float3 c, float maxL, float threshold) {
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    if (threshold > 0.0) {
        if (l <= threshold) return 0.0;
        c *= (l - threshold) / l;
        l -= threshold;
    }
    if (maxL <= 0.0) return c;
    return l > maxL ? c * (maxL / l) : c;
}

// 13-tap downsample (Jimenez, "Next Generation Post Processing in Call of Duty: AW").
fragment half4 bloomDownsample(FullscreenOut in [[stage_in]],
                               texture2d<half> src [[texture(0)]],
                               constant BloomUniforms& u [[buffer(0)]]) {
    float2 uv = in.position.xy / float2(u.dstWidth, u.dstHeight);
    float2 t = float2(u.srcTexelWidth, u.srcTexelHeight);
#define tap(p) clampLum(tapRaw(src, (p)), u.maxLuminance, u.threshold)
    float3 a = tap(uv + t * float2(-2, -2)), b = tap(uv + t * float2(0, -2)), c = tap(uv + t * float2(2, -2));
    float3 d = tap(uv + t * float2(-2, 0)),  e = tap(uv),                     f = tap(uv + t * float2(2, 0));
    float3 g = tap(uv + t * float2(-2, 2)),  h = tap(uv + t * float2(0, 2)),  i = tap(uv + t * float2(2, 2));
    float3 j = tap(uv + t * float2(-1, -1)), k = tap(uv + t * float2(1, -1));
    float3 l = tap(uv + t * float2(-1, 1)),  m = tap(uv + t * float2(1, 1));
    float3 r = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 + (j + k + l + m) * 0.125;
    return half4(half3(min(r, 60000.0)), 1.0h);
}

#undef tap

// 3x3 tent upsample, added (blend: additive) onto the next larger level.
fragment half4 bloomUpsample(FullscreenOut in [[stage_in]],
                             texture2d<half> src [[texture(0)]],
                             constant BloomUniforms& u [[buffer(0)]]) {
    float2 uv = in.position.xy / float2(u.dstWidth, u.dstHeight);
    float2 t = float2(u.srcTexelWidth, u.srcTexelHeight) * u.radius;
    float3 r = tapRaw(src, uv) * 4.0;
    r += (tapRaw(src, uv + t * float2(0, -1)) + tapRaw(src, uv + t * float2(-1, 0)) +
          tapRaw(src, uv + t * float2(1, 0)) + tapRaw(src, uv + t * float2(0, 1))) * 2.0;
    r += tapRaw(src, uv + t * float2(-1, -1)) + tapRaw(src, uv + t * float2(1, -1)) +
         tapRaw(src, uv + t * float2(-1, 1)) + tapRaw(src, uv + t * float2(1, 1));
    return half4(half3(min(r * (u.weight / 16.0), 60000.0)), 1.0h);
}

fragment half4 tonemapFragment(FullscreenOut in [[stage_in]],
                               texture2d<half, access::read> hdr [[texture(0)]],
                               texture2d<half> bloom [[texture(1)]],
                               constant TonemapUniforms& u [[buffer(0)]]) {
    float3 c = float3(hdr.read(uint2(in.position.xy)).rgb);
    if (u.bloomStrength > 0.0) {
        float2 uv = in.position.xy / float2(u.outputWidth, u.outputHeight);
        c += u.bloomStrength * float3(bloom.sample(kLinearClamp, uv).rgb);
    }
    c *= u.exposure;
    c = 1.0 - exp(-c);  // soft shoulder: bright cores saturate toward white
    return half4(half3(c), 1.0h);
}
