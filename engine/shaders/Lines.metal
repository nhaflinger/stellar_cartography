#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// Mirrors LineRenderer's Segment (32 bytes). One instance per segment, 6 vertices each.
struct LineSegment {
    packed_float3 a;   // camera-relative, parsecs
    packed_float3 b;
    uchar4 color;      // sRGB-encoded rgb, linear alpha
    float width;       // pixels
};

struct LineOut {
    float4 position [[position]];
    half4 color;
    float across;      // signed distance from the centre line, pixels
    float halfWidth;
};

constant float2 kCorners[6] = {float2(0, -1), float2(1, -1), float2(0, 1),
                               float2(1, -1), float2(1, 1),  float2(0, 1)};

vertex LineOut lineVertex(uint vid [[vertex_id]], uint iid [[instance_id]],
                          const device LineSegment* segs [[buffer(kLineBufSegments)]],
                          constant LineUniforms& u [[buffer(kLineBufUniforms)]]) {
    LineSegment s = segs[iid];
    LineOut o;
    float4 ca = u.viewProj * float4(float3(s.a), 1.0);
    float4 cb = u.viewProj * float4(float3(s.b), 1.0);

    // Clip against a plane just in front of the eye so segments crossing behind it stay correct.
    const float nearW = 1e-13;
    if (ca.w < nearW && cb.w < nearW) {
        o.position = float4(0, 0, 2, 1);  // culled
        o.color = 0;
        o.across = 0;
        o.halfWidth = 0;
        return o;
    }
    if (ca.w < nearW) ca = mix(ca, cb, (nearW - ca.w) / (cb.w - ca.w));
    if (cb.w < nearW) cb = mix(cb, ca, (nearW - cb.w) / (ca.w - cb.w));

    float2 halfVp = float2(u.viewportWidth, u.viewportHeight) * 0.5;
    float2 sa = ca.xy / ca.w * halfVp;
    float2 sb = cb.xy / cb.w * halfVp;
    float2 d = sb - sa;
    float len = length(d);
    float2 dir = len > 1e-4 ? d / len : float2(1, 0);
    float2 normal = float2(-dir.y, dir.x);

    float2 corner = kCorners[vid];
    float halfWidth = s.width * 0.5;
    float extent = halfWidth + 1.0;  // one extra pixel for anti-aliasing
    float4 c = corner.x < 0.5 ? ca : cb;
    float2 offsetPx = normal * corner.y * extent + dir * (corner.x < 0.5 ? -1.0 : 1.0) * 0.5;
    c.xy += offsetPx / halfVp * c.w;

    o.position = c;
    float4 col = float4(s.color) / 255.0;
    float3 lin = select(pow((col.rgb + 0.055) / 1.055, 2.4), col.rgb / 12.92, col.rgb <= 0.04045);
    o.color = half4(half3(lin), half(col.a));
    o.across = corner.y * extent;
    o.halfWidth = halfWidth;
    return o;
}

fragment half4 lineFragment(LineOut in [[stage_in]]) {
    // Coverage of a line of halfWidth at this pixel; thin lines fade instead of aliasing.
    float coverage = clamp(in.halfWidth + 0.5 - abs(in.across), 0.0, 1.0);
    coverage *= min(in.halfWidth * 2.0, 1.0);
    return half4(in.color.rgb, in.color.a * half(coverage));
}
