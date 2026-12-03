#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// Mirrors FlightRibbon::Vertex (24 bytes).
struct RibbonVertex {
    packed_float3 pos;  // camera-relative
    float u;            // along the ribbon, in ribbon widths (increases toward the destination)
    float v;            // across, -1..1
    float intensity;
};

struct RibbonOut {
    float4 position [[position]];
    float u;
    float v;
    float intensity;
};

vertex RibbonOut ribbonVertex(uint vid [[vertex_id]], const device RibbonVertex* verts [[buffer(kRibbonBufVertices)]],
                              constant RibbonUniforms& un [[buffer(kRibbonBufUniforms)]]) {
    RibbonVertex r = verts[vid];
    RibbonOut o;
    o.position = un.viewProj * float4(float3(r.pos), 1.0);
    o.u = r.u;
    o.v = r.v;
    o.intensity = r.intensity;
    return o;
}

fragment half4 ribbonFragment(RibbonOut in [[stage_in]], constant RibbonUniforms& un [[buffer(kRibbonBufUniforms)]]) {
    float av = abs(in.v);

    // Edges: a thin bright line, about 1.5 px wide, anti-aliased.
    float fwv = max(fwidth(in.v), 1e-6);
    float edge = clamp(1.5 - (1.0 - av) / fwv, 0.0, 1.0);

    // Chevrons pointing toward the destination (tips lead at the centre), drifting that way.
    // Their perspective shape is what shows the ribbon lies flat.
    const float period = 2.4, band = 0.16;
    float p = in.u / period + av * 0.35 - un.time * 0.6;
    float fwp = max(fwidth(p), 1e-6);
    float ph = fract(p);
    float chevron = smoothstep(0.0, fwp, ph) * (1.0 - smoothstep(band - fwp, band, ph));
    chevron *= 1.0 - smoothstep(0.15, 0.4, fwp);  // fade out where they would alias
    chevron *= 1.0 - smoothstep(0.75, 0.95, av);  // keep clear of the edge lines

    float a = in.intensity * (0.045 + 0.5 * edge + 0.2 * chevron);
    float3 srgb = float3(un.colorR, un.colorG, un.colorB);
    float3 lin = select(pow((srgb + 0.055) / 1.055, 2.4), srgb / 12.92, srgb <= 0.04045);
    return half4(half3(lin * min(1.0, 0.8 + 0.2 * in.intensity)), half(clamp(a, 0.0, 0.92)));
}
