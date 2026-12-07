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

    if (flux < u.faintFlux) keep *= u.faintKeep;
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

// The stars fainter than faintFlux as single pixels of the star tree's faint-point glow target
// (each holding the star's light): far from the Sun, Gaia's G < 12 layer crowds into a small patch
// of the view, thousands of points to a pixel, and its faint stars belong in the glow, as the
// tree's do. Bodies (which move) are not drawn here.
struct FieldGlowOut {
    float4 position [[position]];
    float pointSize [[point_size]];
    half3 color;
};

vertex FieldGlowOut fieldGlowVertex(uint vid [[vertex_id]], const device StarRecord* stars [[buffer(kStarBufRecords)]],
                                    constant StarUniforms& u [[buffer(kStarBufUniforms)]]) {
    const StarRecord s = stars[(vid - u.recordBase) * u.glowStride];
    const float3 rel = (float3(s.position) - u.cameraPos.xyz) - u.cameraPosLow.xyz;
    const float d = max(length(rel), 1e-14);
    const float m = s.absMag + 5.0 * log10(d) - 5.0;
    const float flux = exp2(-1.32877124 * (m - u.magReference)) * u.exposure;
    FieldGlowOut o;
    o.pointSize = 1.0;
    o.position = float4(0, 0, 2, 1);
    o.color = 0;
    if (flux >= u.faintFlux || (s.rgbFlags.a & SC_FLAG_BODY)) return o;
    float3 c = srgbToLinear(float3(s.rgbFlags.rgb) / 255.0);
    const float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = max(mix(float3(luma), c, u.glowSaturation), 0.0);
    c /= max(max(c.r, c.g), max(c.b, 1e-4));
    o.position = u.viewProj * float4(rel, 1.0);
    o.color = half3(min(c * (flux * u.glowEnergy * float(u.glowStride)), 60000.0));
    return o;
}

fragment half4 fieldGlowFragment(FieldGlowOut in [[stage_in]]) {
    return half4(in.color, 0.0h);
}

// ---- The star tree --------------------------------------------------------------------------

struct TreePoint {
    ushort x, y, z;
    uchar m, c;
};

struct TreePointEval {
    float4 clip;
    float flux;
    float3 color;
};

static TreePointEval evalTreePoint(uint vid, const device TreePoint* pts, constant TreeDraw& dr,
                                   constant TreeUniforms& u, constant float4* table) {
    const TreePoint p = pts[dr.base + vid];
    const float3 rel = float3(dr.originX, dr.originY, dr.originZ) + (float3(p.x, p.y, p.z) + 0.5) * dr.step;
    TreePointEval e;
    e.flux = table[p.m].w / max(dot(rel, rel), 1e-12);
    e.color = table[p.c].rgb;
    e.clip = u.viewProj * float4(rel, 1.0);
    return e;
}

// The stars bright enough to see: points like the catalogue's.
vertex StarVertexOut treeStarVertex(uint vid [[vertex_id]], const device TreePoint* pts [[buffer(kTreeBufPoints)]],
                                    constant TreeDraw& dr [[buffer(kTreeBufDraw)]],
                                    constant TreeUniforms& u [[buffer(kTreeBufUniforms)]],
                                    constant float4* table [[buffer(kTreeBufTable)]]) {
    const TreePointEval e = evalTreePoint(vid, pts, dr, u, table);
    StarVertexOut o;
    if (e.flux < u.fluxCutoff) {
        o.position = float4(0, 0, 2, 1);
        o.pointSize = 0;
        o.color = 0;
        return o;
    }
    const float intensity = e.flux <= SC_STAR_KNEE ? e.flux : SC_STAR_KNEE * (1.0 + log(e.flux / SC_STAR_KNEE));
    o.position = e.clip;
    o.pointSize = u.pointSize;
    o.color = half3(min(e.color * intensity, 60000.0));
    return o;
}

// The rest: single pixels of the glow target, each holding the star's light.
struct TreeGlowOut {
    float4 position [[position]];
    float pointSize [[point_size]];
    half3 color;
};

vertex TreeGlowOut treeGlowVertex(uint vid [[vertex_id]], const device TreePoint* pts [[buffer(kTreeBufPoints)]],
                                  constant TreeDraw& dr [[buffer(kTreeBufDraw)]],
                                  constant TreeUniforms& u [[buffer(kTreeBufUniforms)]],
                                  constant float4* table [[buffer(kTreeBufTable)]]) {
    const TreePointEval e = evalTreePoint(dr.first + vid * dr.stride, pts, dr, u, table);
    TreeGlowOut o;
    o.pointSize = 1.0;
    if (e.flux >= u.fluxCutoff) {
        o.position = float4(0, 0, 2, 1);
        o.color = 0;
        return o;
    }
    o.position = e.clip;
    o.color = half3(e.color * (e.flux * u.glowEnergy * float(dr.stride)));
    return o;
}

fragment half4 treeGlowFragment(TreeGlowOut in [[stage_in]]) {
    return half4(in.color, 0.0h);
}

// Unopened subtrees: a Gaussian blob of the subtree's light in the glow target, its spread as seen
// (at least about a pixel).
struct TreeSplatOut {
    float4 position [[position]];
    float2 q;           // in sigmas
    half3 color;        // peak light
};

static TreeSplatOut splatOut(float3 c, float sigma, float flux1pc, float3 rgb, uint vid, constant TreeUniforms& u) {
    TreeSplatOut o;
    o.position = float4(0, 0, 2, 1);
    o.q = 0;
    o.color = 0;
    float4 clip = u.viewProj * float4(c, 1.0);
    if (clip.w <= 0.0 || flux1pc <= 0.0) return o;
    const float d2 = max(dot(c, c), 1e-12);
    const float2 corners[6] = {float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1)};
    const float rawSigmaPx = atan2(sigma, sqrt(d2)) / u.pixelAngle;
    if (rawSigmaPx < 0.5) {
        // Smaller than a pixel of the (coarse, then smoothed) target: all its light in one pixel.
        clip.xy += corners[vid] * 0.5 * 2.0 / float2(u.viewportWidth, u.viewportHeight) * clip.w;
        o.position = clip;
        o.color = half3(min(rgb * (flux1pc / d2 * u.glowEnergy), 60000.0));
        return o;
    }
    const float sigmaPx = min(rawSigmaPx, 4.0 * u.viewportHeight);
    const float2 k = corners[vid] * 2.5;  // out to 2.5 sigmas (96 % of the light: scaled back up)
    clip.xy += k * sigmaPx * 2.0 / float2(u.viewportWidth, u.viewportHeight) * clip.w;
    o.position = clip;
    o.q = k;
    const float peak = flux1pc / d2 * u.glowEnergy / (2.0 * M_PI_F * sigmaPx * sigmaPx * 0.9561);
    o.color = half3(min(rgb * peak, 60000.0));
    return o;
}

vertex TreeSplatOut treeSplatVertex(uint vid [[vertex_id]], uint iid [[instance_id]],
                                    const device TreeSplat* splats [[buffer(kTreeBufPoints)]],
                                    constant TreeUniforms& u [[buffer(kTreeBufUniforms)]]) {
    const TreeSplat s = splats[iid];
    return splatOut(float3(s.cx, s.cy, s.cz), s.sigma, s.flux, float3(s.r, s.g, s.b), vid, u);
}

// A cell of an unopened node's light grid: a blob of its light at the cell's centre.
struct TreeCell {
    ushort cell;
    half lum;       // fraction of the subtree's light
    uchar4 rgb;     // colour (linear, brightest channel 255)
};

// A cell as a point sprite (one vertex: vertex work, not fill, is what costs with a million cells):
// a Gaussian of its light, out to 2.5 sigmas, or one pixel if it is smaller than that.
struct TreeCellOut {
    float4 position [[position]];
    float pointSize [[point_size]];
    half3 color;        // peak light (the whole light if one pixel)
    float spread;       // sigmas from the centre to the sprite's edge (0: one flat pixel)
};

vertex TreeCellOut treeCellVertex(uint vid [[vertex_id]], const device TreeCell* cells [[buffer(kTreeBufPoints)]],
                                  constant TreeGridDraw& g [[buffer(kTreeBufDraw)]],
                                  constant TreeUniforms& u [[buffer(kTreeBufUniforms)]]) {
    const TreeCell cl = cells[g.first + vid];
    const uint n = u.gridSize;
    const uint ix = cl.cell % n, iy = (cl.cell / n) % n, iz = cl.cell / (n * n);
    const float3 c = float3(g.originX, g.originY, g.originZ) + (float3(ix, iy, iz) + 0.5) * g.edge;
    TreeCellOut o;
    o.position = u.viewProj * float4(c, 1.0);
    o.pointSize = 1.0;
    o.spread = 0.0;
    o.color = 0;
    const float flux1pc = g.flux * float(cl.lum);
    if (o.position.w <= 0.0 || flux1pc <= 0.0) {
        o.position = float4(0, 0, 2, 1);
        return o;
    }
    const float d2 = max(dot(c, c), 1e-12);
    const float3 rgb = float3(cl.rgb.rgb) / 255.0;
    const float sigmaPx = atan2(g.sigma, sqrt(d2)) / u.pixelAngle;
    if (sigmaPx < 0.5) {
        o.color = half3(min(rgb * (flux1pc / d2 * u.glowEnergy), 60000.0));
        return o;
    }
    o.pointSize = min(5.0 * sigmaPx, 511.0);
    o.spread = 0.5 * o.pointSize / sigmaPx;
    const float peak = flux1pc / d2 * u.glowEnergy / (2.0 * M_PI_F * sigmaPx * sigmaPx * 0.9561);
    o.color = half3(min(rgb * peak, 60000.0));
    return o;
}

fragment half4 treeCellFragment(TreeCellOut in [[stage_in]], float2 pc [[point_coord]]) {
    const float2 q = (pc * 2.0 - 1.0) * in.spread;
    return half4(in.color * half(exp(-0.5 * dot(q, q))), 0.0h);
}

fragment half4 treeSplatFragment(TreeSplatOut in [[stage_in]]) {
    return half4(in.color * half(exp(-0.5 * dot(in.q, in.q))), 0.0h);
}
