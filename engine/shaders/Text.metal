#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// Mirrors TextRenderer's TextVertex (20 bytes).
struct TextVertex {
    packed_float2 position;  // pixels, origin top-left, y down
    packed_float2 uv;        // atlas pixels
    uchar4 color;            // sRGB-encoded rgb, linear alpha
};

struct TextOut {
    float4 position [[position]];
    float2 uv;
    half4 color;
};

vertex TextOut textVertex(uint vid [[vertex_id]],
                          const device TextVertex* verts [[buffer(kTextBufVertices)]],
                          constant TextUniforms& u [[buffer(kTextBufUniforms)]]) {
    TextVertex v = verts[vid];
    TextOut o;
    float2 p = float2(v.position);
    o.position = float4(p.x / u.viewportWidth * 2.0 - 1.0, 1.0 - p.y / u.viewportHeight * 2.0, 0.0, 1.0);
    o.uv = float2(v.uv) / float2(u.atlasWidth, u.atlasHeight);
    float4 c = float4(v.color) / 255.0;
    float3 lin = select(pow((c.rgb + 0.055) / 1.055, 2.4), c.rgb / 12.92, c.rgb <= 0.04045);
    o.color = half4(half3(lin), half(c.a));
    return o;
}

fragment half4 textFragment(TextOut in [[stage_in]], texture2d<half> atlas [[texture(0)]]) {
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    half coverage = atlas.sample(s, in.uv).r;
    // Blending happens in linear space; lift coverage slightly so thin strokes keep their weight.
    coverage = pow(coverage, 0.8h);
    return half4(in.color.rgb, in.color.a * coverage);
}
