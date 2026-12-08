#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#include "Planet.glsl"

// Port of planetFragment (Planet.metal): a sphere (or ellipsoid) ray-cast per pixel, lit by the
// Sun with Lambert shading; image map, night lights, clouds, atmosphere rim and halo, rings.

FRAGMENT_BUFFER(kPlanetBufInstance) readonly buffer Instance { PlanetInstance p; };
FRAGMENT_BUFFER(kPlanetBufUniforms) readonly buffer Uniforms { PlanetUniforms u; };
FRAGMENT_TEXTURE(kPlanetTexDay) uniform texture2D day;
FRAGMENT_TEXTURE(kPlanetTexNight) uniform texture2D night;
FRAGMENT_TEXTURE(kPlanetTexClouds) uniform texture2D clouds;
FRAGMENT_TEXTURE(kPlanetTexRing) uniform texture2D ringTex;

layout(location = 0) in vec3 vRay;
layout(location = 0) out vec4 outColor;

void main() {
    const uint flags = uint(p.axisZ.w);
    const vec3 d = normalize(vRay);
    const vec3 C = p.center.xyz;
    const vec3 L = p.sunDir.xyz;
    const float radiance = p.sunDir.w;

    // Sphere: closest approach h of the ray to the centre; anti-aliased edge over a pixel.
    const float b = dot(d, C);
    const float h2 = max(dot(C, C) - b * b, 0.0);
    const float h = sqrt(h2);
    const float pix = max(b, 1e-6) * u.pixelAngle;  // a pixel, in radii, at the body
    float cover = b > 0.0 ? saturate((1.0 - h) / pix + 0.5) : 0.0;
    float tS = b - sqrt(max(1.0 - h2, 0.0));
    // A triaxial body: the same test in body axes scaled to a unit sphere.
    const bool ellipsoid = (flags & kPlanetEllipsoid) != 0u;
    const vec3 shape = p.shape.xyz;
    if (ellipsoid) {
        const vec3 ce = vec3(dot(C, p.axisX.xyz), dot(C, p.axisY.xyz), dot(C, p.axisZ.xyz)) / shape;
        const vec3 de = vec3(dot(d, p.axisX.xyz), dot(d, p.axisY.xyz), dot(d, p.axisZ.xyz)) / shape;
        const float k = length(de);
        const float be = dot(de, ce) / k;
        const float he2 = max(dot(ce, ce) - be * be, 0.0);
        const float pixE = pix / pow(shape.x * shape.y * shape.z, 1.0 / 3.0);
        cover = be > 0.0 ? saturate((1.0 - sqrt(he2)) / pixE + 0.5) : 0.0;
        tS = (be - sqrt(max(1.0 - he2, 0.0))) / k;
    }

    // The Sun in front of this body hides it.
    if (p.occluder.w > 0.0) {
        const vec3 S = p.occluder.xyz;
        const float bs = dot(d, S);
        if (bs > 0.0 && dot(S, S) - bs * bs < p.occluder.w * p.occluder.w && bs < b) discard;
    }

    vec3 col = vec3(0.0);
    float alpha = 0.0;
    const bool rings = (flags & kPlanetRings) != 0u;
    const vec3 pole = p.axisZ.xyz;

    // Derivatives must be taken in uniform control flow: the map coordinates are worked out for
    // every pixel (Metal tolerates them inside the branch; SPIR-V does not promise it).
    vec3 N = normalize(d * tS - C);
    vec3 bf = vec3(dot(N, p.axisX.xyz), dot(N, p.axisY.xyz), dot(N, pole));
    if (ellipsoid) {  // normal from the gradient; map direction from the centre
        const vec3 P = d * tS - C;
        const vec3 pb = vec3(dot(P, p.axisX.xyz), dot(P, p.axisY.xyz), dot(P, pole));
        const vec3 g = pb / (shape * shape);
        N = normalize(p.axisX.xyz * g.x + p.axisY.xyz * g.y + pole * g.z);
        bf = normalize(pb);
    }
    vec2 uv;
    const vec4 grad = mapGrad(bf, uv);
    // The rings' texture coordinate where the shadow ray (from the surface toward the Sun) and the
    // view ray cross the ring plane, with their screen derivatives (rings: the same for the whole draw).
    float xShadow = 0.0, xRing = 0.0, tR = -1.0;
    vec2 gShadow = vec2(0.0), gRing = vec2(0.0);
    if (rings) {
        const float s = -dot(N, pole) / dot(L, pole);
        xShadow = (length(N + L * s) - p.ring.x) / (p.ring.y - p.ring.x);
        const float dn = dot(d, pole);
        tR = abs(dn) > 1e-6 ? dot(C, pole) / dn : -1.0;
        xRing = (length(d * tR - C) - p.ring.x) / (p.ring.y - p.ring.x);
        gShadow = vec2(dFdx(xShadow), dFdy(xShadow));
        gRing = vec2(dFdx(xRing), dFdy(xRing));
    }

    if (cover > 0.0) {
        const float ndl = dot(N, L);
        vec3 albedo = p.color.rgb;
        if ((flags & kPlanetTexture) != 0u) albedo = textureGrad(sampler2D(day, sMap), uv, grad.xy, grad.zw).rgb;
        if ((flags & kPlanetTint) != 0u) albedo *= p.color.rgb;
        if ((flags & kPlanetClouds) != 0u)
            albedo = mix(albedo, vec3(1.0), textureGrad(sampler2D(clouds, sMap), uv, grad.xy, grad.zw).r);
        float light = max(ndl, 0.0);
        // The rings' shadow on the planet: march from the surface toward the Sun to the ring plane.
        if (rings) {
            const float s = -dot(N, pole) / dot(L, pole);
            if (s > 0.0 && xShadow > 0.0 && xShadow < 1.0)
                light *= 1.0 - 0.85 * textureGrad(sampler2D(ringTex, sLinearMipClamp), vec2(xShadow, 0.5),
                                                  vec2(gShadow.x, 0.0), vec2(gShadow.y, 0.0)).a;
        }
        col = albedo * (light * radiance);
        if ((flags & kPlanetNight) != 0u) {
            const float dark = 1.0 - smoothstep(-0.12, 0.08, ndl);
            col += textureGrad(sampler2D(night, sMap), uv, grad.xy, grad.zw).rgb * (dark * p.ring.z);
        }
        if ((flags & kPlanetGlow) != 0u) col += textureGrad(sampler2D(night, sMap), uv, grad.xy, grad.zw).rgb * p.ring.w;
        // Atmosphere: a rim brightening toward the limb on the lit side.
        if (p.color.w > 0.0) {
            const float mu = saturate(dot(N, -d));
            const float rim = pow(1.0 - mu, 3.0) * smoothstep(-0.2, 0.3, ndl);
            col += p.atmo.rgb * (p.color.w * rim * radiance);
        }
        alpha = cover;
        col *= alpha;
    }
    // Atmosphere halo just outside the limb (additive: alpha 0).
    if (p.color.w > 0.0 && b > 0.0 && h > 1.0 && h < 1.0 + p.atmo.w) {
        const float x = (h - 1.0) / p.atmo.w;
        const vec3 Nh = normalize(d * b - C);
        const float lit = smoothstep(-0.2, 0.3, dot(Nh, L));
        col += p.atmo.rgb * (p.color.w * 0.6 * (1.0 - x) * (1.0 - x) * lit * radiance) * (1.0 - alpha);
    }

    // Rings: where the ray crosses the ring plane.
    if (rings) {
        if (tR > 0.0 && (cover <= 0.0 || tR < tS || cover < 1.0)) {
            const vec3 q = d * tR - C;
            const float x = xRing;
            if (x > 0.0 && x < 1.0) {
                vec4 rc = textureGrad(sampler2D(ringTex, sLinearMipClamp), vec2(x, 0.5),
                                      vec2(gRing.x, 0.0), vec2(gRing.y, 0.0));  // premultiplied
                // Lit face bright, the unlit face (seen through the rings) dimmer; the planet's shadow.
                const float sunEl = dot(L, pole), eyeEl = dot(-C, pole);
                float light = sqrt(abs(sunEl)) * (sign(sunEl) == sign(eyeEl) ? 1.0 : 0.35);
                const float bq = dot(q, L), cq = dot(q, q) - 1.0;
                if (bq < 0.0 && bq * bq - cq > 0.0) light *= 0.04;
                rc.rgb *= light * radiance;
                const bool front = cover <= 0.0 || tR < tS;
                if (front) {
                    col = rc.rgb + col * (1.0 - rc.a);
                    alpha = rc.a + alpha * (1.0 - rc.a);
                } else {  // behind the planet's antialiased edge
                    col += rc.rgb * (1.0 - alpha);
                    alpha += rc.a * (1.0 - alpha);
                }
            }
        }
    }
    const float fade = p.axisY.w;
    if (alpha <= 0.0 && all(lessThanEqual(col, vec3(0.0)))) discard;
    outColor = vec4(col * fade, alpha * fade);
}
