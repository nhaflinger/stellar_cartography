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
    StarRecord s = stars[vid];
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

    // Faint stars: fixed minimum footprint, intensity tracks flux.
    // Bright stars: footprint grows slowly, total energy (size^2 * intensity) still tracks flux.
    // Past pointSizeMax, very slow further growth (see SC_STAR_SIZE_GROWTH); mirrored in
    // Photometry.h starPointSize.
    float size = max(u.pointSizeMin * pow(flux, 0.25), u.pointSizeMin);
    if (size > u.pointSizeMax) {
        float capFlux = pow(u.pointSizeMax / u.pointSizeMin, 4.0);
        size = min(u.pointSizeMax * pow(flux / capFlux, SC_STAR_SIZE_GROWTH), u.pointSizeMax * SC_STAR_SIZE_CEIL);
    }
    float k = u.pointSizeMin / size;
    // Cap the peak so the brightest stars keep a soft profile instead of a flat white disk; beyond
    // this they only grow in size, slowly (and close up they hand over to ResolvedStars).
    float intensity = min(flux * k * k, SC_STAR_PEAK);

    float3 c = srgbToLinear(float3(s.rgbFlags.rgb) / 255.0);
    float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = max(mix(float3(luma), c, u.saturation), 0.0);
    c /= max(max(c.r, c.g), max(c.b, 1e-4));

    o.position = u.viewProj * float4(rel, 1.0);
    o.pointSize = size;
    o.color = half3(c * intensity * keep);  // keep: fade-out while a resolved disk takes over
    return o;
}

fragment half4 starFragment(StarVertexOut in [[stage_in]], float2 pc [[point_coord]]) {
    float2 p = pc * 2.0 - 1.0;
    float r2 = dot(p, p);
    if (r2 > 1.0) discard_fragment();
    // Gaussian core plus a faint halo; the wide glow comes from the bloom pass.
    float a = exp(-r2 * 6.0) + 0.015 * exp(-r2 * 1.5) * (1.0 - r2);
    a *= 1.0 - smoothstep(0.7, 1.0, r2);  // no visible edge at the sprite boundary
    return half4(in.color * half(a), 0.0h);
}
