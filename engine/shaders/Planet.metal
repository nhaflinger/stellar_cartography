#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// Solar System bodies: a sphere ray-cast per pixel on a camera-facing quad, lit by the Sun with
// plain Lambert shading. Image map (or mean colour), Earth's night lights and clouds, a thin
// atmosphere rim and halo, Saturn's rings with the planet's shadow on them and theirs on it, and
// Haumea as an ellipsoid.
// Kept deliberately simple: no scattering, no limb models, no shadows between bodies.

struct PlanetOut {
    float4 position [[position]];
    float3 ray;  // eye -> this point (radii); not normalised
};

constexpr sampler kMap(filter::linear, mip_filter::linear, address::repeat, max_anisotropy(4));
constexpr sampler kRingSampler(filter::linear, mip_filter::linear, address::clamp_to_edge);

vertex PlanetOut planetVertex(uint vid [[vertex_id]],
                              constant PlanetInstance& p [[buffer(kPlanetBufInstance)]],
                              constant PlanetUniforms& u [[buffer(kPlanetBufUniforms)]]) {
    const float2 corner = float2((vid == 1 || vid == 4 || vid == 5) ? 1.0 : -1.0, (vid == 2 || vid == 3 || vid == 5) ? 1.0 : -1.0);
    PlanetOut o;
    if (uint(p.axisZ.w) & kPlanetFullscreen) {  // the eye is within the body's reach: cover the screen
        const uint k = (corner.x > 0 ? 1 : 0) + (corner.y > 0 ? 2 : 0);
        o.position = float4(corner, 0.5, 1.0);
        o.ray = u.rayCorner[k].xyz;
        return o;
    }
    // A square facing the eye at the centre, big enough to hold the body's outline (and rings).
    const float3 C = p.center.xyz;
    const float3 n = normalize(C);
    const float3 up = abs(n.z) < 0.99 ? float3(0, 0, 1) : float3(1, 0, 0);
    const float3 e1 = normalize(cross(n, up)), e2 = cross(e1, n);
    const float3 world = C + (e1 * corner.x + e2 * corner.y) * p.axisX.w;
    o.position = u.viewProj * float4(world * p.center.w, 1.0);
    o.ray = world;
    return o;
}

// Equirectangular map coordinates of a body-fixed unit vector; derivatives taken across the
// longitude seam without the jump (the wrapped coordinate with the smaller change is used).
static float4 mapGrad(float3 b, thread float2& uv) {
    const float lon = atan2(b.y, b.x), lat = asin(clamp(b.z, -1.0, 1.0));
    uv = float2(0.5 + lon * (0.5 / M_PI_F), 0.5 - lat * (1.0 / M_PI_F));
    const float u2 = fract(uv.x + 0.5);
    float2 dx = float2(dfdx(uv.x), dfdx(uv.y)), dy = float2(dfdy(uv.x), dfdy(uv.y));
    const float dx2 = dfdx(u2), dy2 = dfdy(u2);
    if (abs(dx2) < abs(dx.x)) dx.x = dx2;
    if (abs(dy2) < abs(dy.x)) dy.x = dy2;
    return float4(dx, dy);
}

fragment half4 planetFragment(PlanetOut in [[stage_in]],
                              constant PlanetInstance& p [[buffer(kPlanetBufInstance)]],
                              constant PlanetUniforms& u [[buffer(kPlanetBufUniforms)]],
                              texture2d<half> day [[texture(kPlanetTexDay)]],
                              texture2d<half> night [[texture(kPlanetTexNight)]],
                              texture2d<half> clouds [[texture(kPlanetTexClouds)]],
                              texture2d<half> ringTex [[texture(kPlanetTexRing)]]) {
    const uint flags = uint(p.axisZ.w);
    const float3 d = normalize(in.ray);
    const float3 C = p.center.xyz;
    const float3 L = p.sunDir.xyz;
    const float radiance = p.sunDir.w;

    // Sphere: closest approach h of the ray to the centre; anti-aliased edge over a pixel.
    const float b = dot(d, C);
    const float h2 = max(dot(C, C) - b * b, 0.0);
    const float h = sqrt(h2);
    const float pix = max(b, 1e-6) * u.pixelAngle;  // a pixel, in radii, at the body
    float cover = b > 0 ? saturate((1.0 - h) / pix + 0.5) : 0.0;
    float tS = b - sqrt(max(1.0 - h2, 0.0));
    // A triaxial body: the same test in body axes scaled to a unit sphere.
    const bool ellipsoid = (flags & kPlanetEllipsoid) != 0;
    const float3 shape = p.shape.xyz;
    if (ellipsoid) {
        const float3 ce = float3(dot(C, p.axisX.xyz), dot(C, p.axisY.xyz), dot(C, p.axisZ.xyz)) / shape;
        const float3 de = float3(dot(d, p.axisX.xyz), dot(d, p.axisY.xyz), dot(d, p.axisZ.xyz)) / shape;
        const float k = length(de);
        const float be = dot(de, ce) / k;
        const float he2 = max(dot(ce, ce) - be * be, 0.0);
        const float pixE = pix / pow(shape.x * shape.y * shape.z, 1.0 / 3.0);
        cover = be > 0 ? saturate((1.0 - sqrt(he2)) / pixE + 0.5) : 0.0;
        tS = (be - sqrt(max(1.0 - he2, 0.0))) / k;
    }

    // The Sun in front of this body hides it.
    if (p.occluder.w > 0) {
        const float3 S = p.occluder.xyz;
        const float bs = dot(d, S);
        if (bs > 0 && dot(S, S) - bs * bs < p.occluder.w * p.occluder.w && bs < b) discard_fragment();
    }

    half3 col = 0;
    half alpha = 0;
    const bool rings = (flags & kPlanetRings) != 0;
    const float3 pole = p.axisZ.xyz;

    if (cover > 0) {
        const float3 P = d * tS - C;  // the surface point, from the centre
        float3 N = normalize(P);
        float3 bf = float3(dot(N, p.axisX.xyz), dot(N, p.axisY.xyz), dot(N, pole));
        if (ellipsoid) {  // normal from the gradient; map direction from the centre
            const float3 pb = float3(dot(P, p.axisX.xyz), dot(P, p.axisY.xyz), dot(P, pole));
            const float3 g = pb / (shape * shape);
            N = normalize(p.axisX.xyz * g.x + p.axisY.xyz * g.y + pole * g.z);
            bf = normalize(pb);
        }
        const float ndl = dot(N, L);
        half3 albedo = half3(p.color.rgb);
        float2 uv;
        float4 g = mapGrad(bf, uv);
        if (flags & kPlanetTexture) albedo = day.sample(kMap, uv, gradient2d(g.xy, g.zw)).rgb;
        if (flags & kPlanetTint) albedo *= half3(p.color.rgb);
        if (flags & kPlanetClouds) albedo = mix(albedo, half3(1.0h), clouds.sample(kMap, uv, gradient2d(g.xy, g.zw)).r);
        float light = max(ndl, 0.0);
        // The rings' shadow on the planet: march from the surface toward the Sun to the ring plane.
        if (rings) {
            const float s = -dot(N, pole) / dot(L, pole);
            if (s > 0) {
                const float r = length(N + L * s);
                const float x = (r - p.ring.x) / (p.ring.y - p.ring.x);
                if (x > 0 && x < 1) light *= 1.0 - 0.85 * float(ringTex.sample(kRingSampler, float2(x, 0.5)).a);
            }
        }
        col = albedo * half(light * radiance);
        if (flags & kPlanetNight) {
            const float dark = 1.0 - smoothstep(-0.12, 0.08, ndl);
            col += night.sample(kMap, uv, gradient2d(g.xy, g.zw)).rgb * half(dark * p.ring.z);
        }
        if (flags & kPlanetGlow) col += night.sample(kMap, uv, gradient2d(g.xy, g.zw)).rgb * half(p.ring.w);
        // Atmosphere: a rim brightening toward the limb on the lit side.
        if (p.color.w > 0) {
            const float mu = saturate(dot(N, -d));
            const float rim = pow(1.0 - mu, 3.0) * smoothstep(-0.2, 0.3, ndl);
            col += half3(p.atmo.rgb * (p.color.w * rim * radiance));
        }
        alpha = half(cover);
        col *= alpha;
    }
    // Atmosphere halo just outside the limb (additive: alpha 0).
    if (p.color.w > 0 && b > 0 && h > 1.0 && h < 1.0 + p.atmo.w) {
        const float x = (h - 1.0) / p.atmo.w;
        const float3 N = normalize(d * b - C);
        const float lit = smoothstep(-0.2, 0.3, dot(N, L));
        col += half3(p.atmo.rgb * (p.color.w * 0.6 * (1.0 - x) * (1.0 - x) * lit * radiance)) * (1.0h - alpha);
    }

    // Rings: where the ray crosses the ring plane.
    if (rings) {
        const float dn = dot(d, pole);
        const float tR = abs(dn) > 1e-6 ? dot(C, pole) / dn : -1.0;
        if (tR > 0 && (cover <= 0 || tR < tS || cover < 1)) {
            const float3 q = d * tR - C;
            const float r = length(q);
            const float x = (r - p.ring.x) / (p.ring.y - p.ring.x);
            if (x > 0 && x < 1) {
                half4 rc = ringTex.sample(kRingSampler, float2(x, 0.5));  // premultiplied
                // Lit face bright, the unlit face (seen through the rings) dimmer; the planet's shadow.
                const float sunEl = dot(L, pole), eyeEl = dot(-C, pole);
                float light = sqrt(abs(sunEl)) * (sign(sunEl) == sign(eyeEl) ? 1.0 : 0.35);
                const float bq = dot(q, L), cq = dot(q, q) - 1.0;
                if (bq < 0 && bq * bq - cq > 0) light *= 0.04;
                rc.rgb *= half(light * radiance);
                const bool front = cover <= 0 || tR < tS;
                if (front) {
                    col = rc.rgb + col * (1.0h - rc.a);
                    alpha = rc.a + alpha * (1.0h - rc.a);
                } else {  // behind the planet's antialiased edge
                    col += rc.rgb * (1.0h - alpha);
                    alpha += rc.a * (1.0h - alpha);
                }
            }
        }
    }
    const half fade = half(p.axisY.w);
    if (alpha <= 0 && all(col <= 0)) discard_fragment();
    return half4(col * fade, alpha * fade);
}

// Shape models: the mesh in body axes, in the body's radii, lit the same way (Lambert, smooth
// normals) and mapped by direction from the centre where the body has a map. Depth is the eye
// distance across the body, inside this body's slice of the depth range (PlanetInstance.depth).

struct BodyMeshOut {
    float4 position [[position]];
    float3 ray;     // eye -> this point (radii)
    float3 normal;  // world axes
    float3 body;    // body-fixed position (radii)
};

vertex BodyMeshOut bodyMeshVertex(uint vid [[vertex_id]],
                                  const device BodyMeshVertex* verts [[buffer(kPlanetBufMesh)]],
                                  constant PlanetInstance& p [[buffer(kPlanetBufInstance)]],
                                  constant PlanetUniforms& u [[buffer(kPlanetBufUniforms)]]) {
    const BodyMeshVertex v = verts[vid];
    const float3 pb = float3(v.px, v.py, v.pz), nb = float3(v.nx, v.ny, v.nz);
    const float3 world = p.center.xyz + p.axisX.xyz * pb.x + p.axisY.xyz * pb.y + p.axisZ.xyz * pb.z;
    BodyMeshOut o;
    o.position = u.viewProj * float4(world * p.center.w, 1.0);
    const float z = p.depth.x + p.depth.y * saturate((length(world) - p.depth.z) * p.depth.w);
    o.position.z = z * o.position.w;
    o.ray = world;
    o.normal = p.axisX.xyz * nb.x + p.axisY.xyz * nb.y + p.axisZ.xyz * nb.z;
    o.body = pb;
    return o;
}

fragment half4 bodyMeshFragment(BodyMeshOut in [[stage_in]],
                                constant PlanetInstance& p [[buffer(kPlanetBufInstance)]],
                                texture2d<half> day [[texture(kPlanetTexDay)]]) {
    const uint flags = uint(p.axisZ.w);
    const float3 d = normalize(in.ray);
    // The Sun in front of this body hides it.
    if (p.occluder.w > 0) {
        const float3 S = p.occluder.xyz;
        const float bs = dot(d, S);
        if (bs > 0 && dot(S, S) - bs * bs < p.occluder.w * p.occluder.w && bs < length(in.ray)) discard_fragment();
    }
    half3 albedo = half3(p.color.rgb);
    float2 uv;
    const float4 g = mapGrad(normalize(in.body), uv);
    if (flags & kPlanetTexture) albedo = day.sample(kMap, uv, gradient2d(g.xy, g.zw)).rgb;
    const float light = max(dot(normalize(in.normal), p.sunDir.xyz), 0.0);
    const half fade = half(p.axisY.w);
    return half4(albedo * half(light * p.sunDir.w) * fade, fade);
}
