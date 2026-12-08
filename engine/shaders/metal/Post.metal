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

// A tap scaled by the disk boost where a resolved disk covers it (alpha = coverage).
static float3 tapBoost(texture2d<half> t, float2 uv, float boost) {
    const float4 c = float4(t.sample(kLinearClamp, uv));
    return c.rgb * (1.0 + (boost - 1.0) * c.a);
}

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
                               constant BloomUniforms& u [[buffer(0)]],
                               constant BloomDisks& disks [[buffer(1)]]) {
    float2 uv = in.position.xy / float2(u.dstWidth, u.dstHeight);
    float2 t = float2(u.srcTexelWidth, u.srcTexelHeight);
    // Resolved disks glare by their real brightness (BloomDisks). The list only says which
    // star's boost applies here (a generous circle, as an off-axis sphere projects to an
    // ellipse); where the disk actually is comes from the HDR alpha, which holds the ray-cast
    // disk's coverage (point stars write 0).
    float boost = 1.0;
    const float aspect = u.dstWidth / u.dstHeight;
    for (int i = 0; i < int(disks.count); ++i) {
        const float4 dk = float4(disks.disk[i][0], disks.disk[i][1], disks.disk[i][2], disks.disk[i][3]);
        if (length((uv - dk.xy) * float2(aspect, 1.0)) < 3.0 * dk.z + 0.02) boost = max(boost, dk.w);
    }
#define tap(p) clampLum(tapBoost(src, (p), boost), u.maxLuminance, u.threshold)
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

// Linear below the knee, then an exponential shoulder with matching slope, reaching 1 asymptotically.
static float toneCurve(float x, float knee) {
    return x < knee ? x : knee + (1.0 - knee) * (1.0 - exp(-(x - knee) / (1.0 - knee)));
}

fragment half4 tonemapFragment(FullscreenOut in [[stage_in]],
                               texture2d<half, access::read> hdr [[texture(0)]],
                               texture2d<half> bloom [[texture(1)]],
                               constant TonemapUniforms& u [[buffer(0)]]) {
    const float4 h = float4(hdr.read(uint2(in.position.xy)));
    float3 c = h.rgb;
    if (u.bloomStrength > 0.0) {
        float2 uv = in.position.xy / float2(u.outputWidth, u.outputHeight);
        // Mostly held off a resolved disk (alpha = its coverage): the glare surrounds the
        // star, and the disk keeps its own centre-to-limb shading instead of burning out.
        c += u.bloomStrength * (1.0 - 0.85 * h.a) * float3(bloom.sample(kLinearClamp, uv).rgb);
    }
    c *= u.exposure;
    // Tone curve on luminance, keeping the hue: linear up to a knee (faint stars, limbs and
    // spots keep their true contrast), then a long, smooth exponential shoulder toward white.
    // Path to white: the brightest channel follows the same curve on its own, so as it rolls off
    // the colour moves gradually toward white at the same luminance. Hot cores burn out to white
    // rather than going neon, with no visible edge where the whitening starts (it begins at the
    // knee, smoothly). Below the knees nothing changes.
    float L = dot(c, float3(0.2126, 0.7152, 0.0722));
    if (L <= 0.0) return half4(0.0h, 0.0h, 0.0h, 1.0h);
    float M = max(c.r, max(c.g, c.b));
    // The channel curve's higher knee keeps colours saturated until they are really bright.
    float Ld = toneCurve(L, 0.45), Md = toneCurve(M, 0.8);
    float3 d = c * (Ld / L);
    float dm = M * (Ld / L);  // d's brightest channel; Md >= Ld always
    if (dm > Md) d = mix(d, float3(Ld), (dm - Md) / max(dm - Ld, 1e-6));
    return half4(half3(saturate(d)), 1.0h);
}
