#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// Resolved stars: a camera-facing quad per star; each pixel intersects its view ray with the
// sphere. The disk is opaque (premultiplied alpha, hides what is behind it); the corona outside
// the limb is purely additive.

struct SurfaceOut {
    float4 position [[position]];
    float3 rel;                    // camera-relative position on the quad (view ray direction)
    float3 center [[flat]];
    float radius [[flat]];
    float3 color [[flat]];
    float fade [[flat]];
    float radiance [[flat]];
    float corona [[flat]];
    float seed [[flat]];
};

constant float2 kQuadCorners[6] = {float2(-1, -1), float2(1, -1), float2(-1, 1),
                                   float2(1, -1),  float2(1, 1),  float2(-1, 1)};

vertex SurfaceOut surfaceVertex(uint vid [[vertex_id]], uint iid [[instance_id]],
                                const device SurfaceInstance* inst [[buffer(kSurfBufInstances)]],
                                constant SurfaceUniforms& u [[buffer(kSurfBufUniforms)]]) {
    SurfaceInstance s = inst[iid];
    float3 C = float3(s.centerX, s.centerY, s.centerZ);
    float dist = length(C);
    float3 dir = C / dist;
    float3 up = abs(dir.z) < 0.99 ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 ax = normalize(cross(dir, up));
    float3 ay = cross(ax, dir);

    // Cover the corona out to 4 angular radii (capped short of 90 degrees).
    float angR = asin(min(s.radius / dist, 0.9999));
    float outer = min(angR * 4.0, 1.45);
    float half_ = dist * tan(outer);

    float2 c = kQuadCorners[vid];
    float3 p = C + (ax * c.x + ay * c.y) * half_;

    SurfaceOut o;
    o.position = u.viewProj * float4(p, 1.0);
    o.rel = p;
    o.center = C;
    o.radius = s.radius;
    o.color = float3(s.colorR, s.colorG, s.colorB);
    o.fade = s.fade;
    o.radiance = s.surfaceRadiance;
    o.corona = s.coronaStrength;
    o.seed = s.seed;
    return o;
}

// ---- value noise for granulation -----------------------------------------------------

static float hash3(float3 p) {
    p = fract(p * 0.3183099 + 0.1);
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

static float noise3(float3 x) {
    float3 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash3(i + float3(0, 0, 0)), hash3(i + float3(1, 0, 0)), f.x),
                   mix(hash3(i + float3(0, 1, 0)), hash3(i + float3(1, 1, 0)), f.x), f.y),
               mix(mix(hash3(i + float3(0, 0, 1)), hash3(i + float3(1, 0, 1)), f.x),
                   mix(hash3(i + float3(0, 1, 1)), hash3(i + float3(1, 1, 1)), f.x), f.y),
               f.z);
}

static float fbm(float3 p) {
    float v = 0.0, a = 0.5;
    for (int i = 0; i < 4; ++i) {
        v += a * noise3(p);
        p = p * 2.03 + float3(1.7, 9.2, 3.1);
        a *= 0.5;
    }
    return v;  // ~0..1, mean ~0.47
}

fragment half4 surfaceFragment(SurfaceOut in [[stage_in]], constant SurfaceUniforms& u [[buffer(kSurfBufUniforms)]]) {
    float3 D = normalize(in.rel);
    float3 C = in.center;
    float R = in.radius;
    float dC = length(C);
    float b = dot(D, C);                       // distance along the ray to closest approach
    float perp = sqrt(max(dot(C, C) - b * b, 0.0));
    float ang = atan2(perp, b);                // angle between this ray and the star centre
    float angR = asin(min(R / dC, 1.0));       // angular radius of the disk

    // Anti-aliased disk edge, one pixel wide.
    float cov = clamp((angR - ang) / u.pixelAngle + 0.5, 0.0, 1.0) * in.fade;

    float3 rgb = 0.0;
    if (cov > 0.0) {
        float t = b - sqrt(max(R * R - perp * perp, 0.0));
        float3 N = normalize(D * t - C);
        float mu = saturate(dot(N, -D));
        // Limb darkening, stronger in blue than red: the limb is dimmer and slightly redder.
        float3 limb = 1.0 - float3(0.45, 0.60, 0.78) * (1.0 - mu);
        // Granulation: slowly evolving convective cells, a few percent in contrast.
        float3 q = N * 38.0 + float3(in.seed, in.seed * 1.7, in.seed * 0.3) + float3(0.0, 0.0, u.time * 0.015);
        float g = 1.0 + 0.10 * (fbm(q) - 0.47);
        rgb = in.color * in.radiance * limb * g * cov;
    }

    // Faint corona outside the limb, falling off over a few stellar radii.
    float x = ang / max(angR, 1e-12);
    if (x > 1.0) {
        float k = in.corona * exp(-(x - 1.0) * 2.5) / (x * x) * (1.0 - smoothstep(3.0, 4.0, x));
        rgb += in.color * in.radiance * k * (1.0 - cov);
    }
    // Opaque only once the star's point has faded out: during the cross-fade the disk must not
    // hide the point beneath it, or the two would carry less light than either alone.
    return half4(half3(min(rgb, 60000.0)), half(cov * smoothstep(0.9, 1.0, in.fade)));
}
