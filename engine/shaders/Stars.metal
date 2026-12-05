#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// Mirrors data::StarRecord / SCST v1 record (20 bytes).
struct StarRecord {
    packed_float3 position;
    float absMag;
    uchar4 rgbFlags;  // r, g, b (sRGB-encoded hue), flags
};

struct StarVertexOut {
    float4 position [[position]];
    float pointSize [[point_size]];
    half3 color;      // linear, already scaled by intensity
};

static float3 srgbToLinear(float3 c) {
    return select(pow((c + 0.055) / 1.055, 2.4), c / 12.92, c <= 0.04045);
}

vertex StarVertexOut starVertex(uint vid [[vertex_id]],
                                const device StarRecord* stars [[buffer(kStarBufRecords)]],
                                constant StarUniforms& u [[buffer(kStarBufUniforms)]],
                                constant StarSuppressList& sup [[buffer(kStarBufSuppress)]]) {
    StarRecord s = stars[vid - u.recordBase];
    StarVertexOut o;

    // (pos - high) is exact when the camera is near the star; then subtract the low part.
    float3 rel = (float3(s.position) - u.cameraPos.xyz) - u.cameraPosLow.xyz;
    float d = max(length(rel), 1e-14);
    float keep = 1.0;
    for (uint i = 0; i < sup.count; ++i)
        if (sup.index[i] == vid) keep = sup.keep[i];
    float m = s.absMag + 5.0 * log10(d) - 5.0;                          // apparent magnitude from the camera
    float flux = exp2(-1.32877124 * (m - u.magReference)) * u.exposure;        // 10^(-0.4 (m - ref))

    if (flux < u.fluxCutoff || keep <= 0.0) {
        o.position = float4(0, 0, 2, 1);  // outside the clip volume: culled
        o.pointSize = 0;
        o.color = 0;
        return o;
    }

    // Every star is the same small point; only its light differs. A bright star looks bigger
    // because the bloom pass spreads its light (a lens-like glow), not because its point grows.
    // Light is linear in flux, compressed logarithmically past SC_STAR_KNEE (mirrors starLight in
    // Photometry.h).
    float size = u.pointSizeMin;
    float intensity = flux <= SC_STAR_KNEE ? flux : SC_STAR_KNEE * (1.0 + log(flux / SC_STAR_KNEE));
    // Planets and moons shine by reflected light: however bright, their point stays under the
    // bloom threshold, so they never glow like stars.
    if (s.rgbFlags.a & SC_FLAG_BODY) intensity = min(intensity, SC_BODY_POINT_MAX);

    float3 c = srgbToLinear(float3(s.rgbFlags.rgb) / 255.0);
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = max(mix(float3(luma), c, u.saturation), 0.0);
    c /= max(max(c.r, c.g), max(c.b, 1e-4));
    if (u.tint > 0.0) c = float3(0.2, 1.0, 0.35);

    o.position = u.viewProj * float4(rel, 1.0);
    o.pointSize = size;
    o.color = half3(min(c * intensity * keep, 60000.0));  // keep: cross-fade to a resolved disk
    return o;
}

fragment half4 starFragment(StarVertexOut in [[stage_in]], float2 pc [[point_coord]]) {
    float2 p = pc * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard_fragment();
    // A tight Gaussian, a pixel or two across: the star's own image. All glow comes from bloom.
    float a = exp(-r2 * 6.0) * (1.0 - smoothstep(0.7, 1.0, r2));
    return half4(in.color * half(a), 0.0h);
}
