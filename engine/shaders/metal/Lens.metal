#include <metal_stdlib>
#include "ShaderShared.h"

using namespace metal;

// A black hole's gravitational lensing and its accretion flow, as a full-screen pass over the
// finished HDR scene (render/BlackHoleLens). Each pixel's ray is followed backwards from the eye:
//
//   far from the hole (impact parameter above marchImpact): the weak-field deflection
//     alpha = (Rs / b)(1 + cos theta0), bent at the closest approach (theta0: the angle at the
//     eye between the ray and the hole), which makes the stretched arcs and the Einstein ring;
//   near it: the photon's orbit, u'' + u = 1.5 u^2 (u = Rs / r, primes d/dphi), stepped (RK4)
//     until it escapes, falls in (the shadow), or meets the disc.
//
// Where the ray leaves, the light comes from the scene where that direction is on screen, else
// from the sky dome. A thin disc is opaque, with a standard thin disc's temperature profile,
// Doppler beaming and gravitational redshift; Sgr A*'s glow is optically thin, summed along the
// ray. Lengths in Schwarzschild radii, the hole at the origin.

constexpr sampler kScene(filter::linear, address::clamp_to_edge);
constexpr sampler kDome(filter::linear, mip_filter::linear, s_address::repeat, t_address::clamp_to_edge);
constexpr sampler kLut(filter::linear, address::clamp_to_edge);

// The sky dome's light in direction d (as skyFragment, without the star tree's screen-space glow:
// the dome's own starlight stands in for it), for rays that leave off screen.
static float3 domeLight(float3 d, constant SkyUniforms& s, texture2d<half> dome) {
    const float l = atan2(d.y, d.x) * (0.5 / M_PI_F);
    const float2 tc = float2(fract(l), asin(clamp(d.z, -1.0, 1.0)) / M_PI_F + 0.5);
    const float4 t = float4(dome.sample(kDome, tc, level(1.0)));
    float3 col = t.rgb * s.starlight + t.a * s.emission.rgb * s.emission.w;
    const float L = max(max(col.r, col.g), col.b);
    if (s.contrast != 1.0 && L > 0.0) col *= pow(L / s.contrastRef, s.contrast - 1.0);
    col *= s.gain;
    const float peak = max(max(col.r, col.g), col.b);
    const float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
    col = max(mix(float3(luma), col, s.saturation), 0.0);
    col *= peak / max(max(max(col.r, col.g), col.b), 1e-12);
    return min(col * s.scale, 60000.0);
}

// The light arriving from direction d: the scene where d is on screen (faded into the dome
// toward the screen's edge), else the dome. alpha: the scene's resolved-disk coverage.
static float4 background(float3 d, constant LensUniforms& u, constant SkyUniforms& s, texture2d<half> scene,
                         texture2d<half> dome) {
    const float4 c = u.viewProj * float4(d, 1.0);
    float4 onScreen = 0.0;
    float w = 0.0;
    if (c.w > 0.0) {
        const float2 ndc = c.xy / c.w;
        const float edge = max(abs(ndc.x), abs(ndc.y));
        w = 1.0 - smoothstep(0.94, 1.0, edge);
        if (w > 0.0) onScreen = float4(scene.sample(kScene, float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5)));
    }
    if (w >= 1.0) return onScreen;
    return float4(mix(domeLight(d, s, dome), onScreen.rgb, w), onScreen.a * w);
}

static float3 blackbody(float t, constant LensUniforms& u, texture2d<half> lut) {
    const float x = (log10(max(t, 1.0)) - u.lutMinLog) / (u.lutMaxLog - u.lutMinLog);
    return float3(lut.sample(kLut, float2(clamp(x, 0.0, 1.0), 0.5)).rgb);
}

// A thin disc's light where a ray meets it at p (radius r), k: the light's direction of travel
// (toward the eye). Temperature T(r) ~ (r/rin)^-3/4 (1 - sqrt(rin/r))^1/4, scaled so its peak is
// discTemp; the gas orbits at the Keplerian speed (prograde about the normal), so the light is
// shifted by g = Doppler x gravitational redshift: seen temperature g T, radiance ~ (g T)^4.
static float3 discLight(float3 p, float r, float3 k, constant LensUniforms& u, texture2d<half> lut) {
    const float x = u.discInner / r;
    const float f = pow(x, 0.75) * pow(max(1.0 - sqrt(x), 0.0), 0.25) / 0.48781;
    const float3 v = normalize(cross(u.discNormal.xyz, p));
    const float beta = min(sqrt(0.5 / max(r - 1.0, 0.5)), 0.95);
    const float doppler = sqrt(1.0 - beta * beta) / (1.0 - beta * dot(v, k));
    const float g = doppler * sqrt(max(1.0 - 1.0 / r, 0.0));
    // Radiance ~ (g T)^4, shown as its square root (the disc's range is far beyond a screen's:
    // this keeps its outer parts in view and the beamed side brighter), logarithmic past 1.
    const float I = (g * f) * (g * f);
    const float radiance = u.discRadiance * (I < 1.0 ? I : 1.0 + log(I));
    return blackbody(u.discTemp * f * g, u, lut) * radiance;
}

// Where the segment p0 + dir t (0 < t < tMax) crosses the disc between its edges.
static bool discHit(float3 p0, float3 dir, float tMax, constant LensUniforms& u, thread float3& p, thread float& r) {
    const float3 n = u.discNormal.xyz;
    const float denom = dot(dir, n);
    if (abs(denom) < 1e-7) return false;
    const float t = -dot(p0, n) / denom;
    if (!(t > 0.0 && t < tMax)) return false;
    p = p0 + dir * t;
    r = length(p);
    return r >= u.discInner && r <= u.discOuter;
}

// The disc's opacity: solid, thinning to nothing over its outer part (it is drawn only out to
// where it still glows, and must not end in a hard edge).
static float discOpacity(float r, constant LensUniforms& u) {
    return 1.0 - smoothstep(0.6 * u.discOuter, u.discOuter, r);
}

// Sgr A*'s glow: emissivity ~ r^-2, fading out past discOuter, and gone by marchImpact (rays
// passing farther out are not traced, so the glow must end inside them).
static float glowEmissivity(float r, constant LensUniforms& u) {
    const float q = r / u.discOuter;
    return u.discRadiance / (r * r) * exp(-q * q) * (1.0 - smoothstep(0.5 * u.marchImpact, u.marchImpact, r));
}

fragment half4 lensFragment(float4 pos [[position]], constant LensUniforms& u [[buffer(0)]],
                            constant SkyUniforms& s [[buffer(1)]], texture2d<half> scene [[texture(0)]],
                            texture2d<half> dome [[texture(1)]], texture2d<half> lut [[texture(2)]]) {
    const float2 uv = pos.xy / float2(u.viewportWidth, u.viewportHeight);
    const float3 d = normalize(mix(mix(u.rayCorner[2].xyz, u.rayCorner[3].xyz, uv.x),
                                   mix(u.rayCorner[0].xyz, u.rayCorner[1].xyz, uv.x), uv.y));
    const float3 o = u.eye.xyz;
    const float r0 = length(o);
    const float3 e1 = o / r0;
    const float cosPsi = dot(d, e1);          // > 0: heading away from the hole
    const float3 perp = d - cosPsi * e1;
    const float sinPsi = length(perp);
    // The impact parameter (exact for the Schwarzschild metric, seen by a static observer).
    const float b = r0 * sinPsi / sqrt(max(1.0 - 1.0 / r0, 1e-6));
    const bool thin = u.discNormal.w == SC_LENS_DISC_THIN;
    const bool glow = u.discNormal.w == SC_LENS_DISC_GLOW;

    if (b > u.marchImpact) {
        // Weak field: one bend, at the closest approach; to second order (the full pass bends
        // 2/b (1 + 15 pi / 32b)), so it meets the traced rays without a seam.
        const float alpha = (1.0 + max(-cosPsi, -1.0)) / b * (1.0 + 1.4726216 / b);
        const float tStar = -dot(o, d);
        const float3 pc = tStar > 0.0 ? o + d * tStar : o;
        const float3 toward = -normalize(pc - d * dot(pc, d) + 1e-9);
        const float3 dOut = normalize(d * cos(alpha) + toward * sin(alpha));
        float3 light = 0.0;
        float trans = 1.0;
        if (thin) {
            float3 p;
            float r;
            if (tStar > 0.0 && discHit(o, d, tStar, u, p, r)) {
                const float a = discOpacity(r, u);
                light += a * discLight(p, r, -d, u, lut), trans *= 1.0 - a;
            }
            if (trans > 0.0 && discHit(pc, dOut, 1e30, u, p, r)) {
                const float a = discOpacity(r, u);
                light += trans * a * discLight(p, r, -dOut, u, lut), trans *= 1.0 - a;
            }
            if (trans <= 0.0) return half4(half3(light), 0.0h);
        }
        const float4 behind = alpha * u.eye.w < 0.05 ? float4(scene.read(uint2(pos.xy)))  // under a twentieth of a pixel
                                                     : background(dOut, u, s, scene, dome);
        return half4(float4(behind.rgb * trans + light, behind.a * trans));
    }

    // Strong field: the photon's orbit, in its plane (e1 toward the eye's position, e2 along the
    // ray's sideways part), as u(phi).
    if (sinPsi < 1e-6) {  // straight at or away from the hole
        if (cosPsi < 0.0) return half4(0.0h);
        return half4(background(d, u, s, scene, dome));
    }
    const float3 e2 = perp / sinPsi;
    float uu = 1.0 / r0, du = -uu * cosPsi / sinPsi, phi = 0.0;
    float3 prev = o;
    float3 glowSum = 0.0;  // light picked up on the way (glow, translucent disc)
    float trans = 1.0;     // and the share of what lies beyond still let through
    const float3 glowColour = glow ? blackbody(u.discTemp, u, lut) : float3(0.0);
    const int steps = int(u.maxSteps);
    for (int i = 0; i < steps; ++i) {
        // Steps in phi: fine near the photon sphere (u = 2/3), longer farther out, where the
        // path is nearly straight (u'' = -u: RK4 follows it closely in long steps).
        const float h = clamp(u.stepAngle / (3.0 * uu), u.stepAngle, 8.0 * u.stepAngle);
        // RK4 on (u, u'), u'' = -u + 1.5 u^2.
        const float k1u = du, k1d = -uu + 1.5 * uu * uu;
        const float u2 = uu + 0.5 * h * k1u, d2 = du + 0.5 * h * k1d;
        const float k2u = d2, k2d = -u2 + 1.5 * u2 * u2;
        const float u3 = uu + 0.5 * h * k2u, d3 = du + 0.5 * h * k2d;
        const float k3u = d3, k3d = -u3 + 1.5 * u3 * u3;
        const float u4 = uu + h * k3u, d4 = du + h * k3d;
        const float k4u = d4, k4d = -u4 + 1.5 * u4 * u4;
        const float un = uu + h / 6.0 * (k1u + 2.0 * k2u + 2.0 * k3u + k4u);
        const float dn = du + h / 6.0 * (k1d + 2.0 * k2d + 2.0 * k3d + k4d);
        const float phin = phi + h;
        if (un >= 1.0) return half4(half3(glowSum), 0.0h);  // through the horizon: the shadow
        if (un <= 0.0 || (un < 0.25 / u.marchImpact && dn < 0.0)) {
            // Escaped, or out past the traced region and leaving: the rest of the path is nearly
            // straight (u = sin(phiInf - phi) / b), plus the weak bend still to come,
            // (1 - cos(phiInf - phi)) / b: its direction at infinity.
            float phiInf = phi + h * uu / max(uu - un, 1e-12);
            if (un > 0.0) {
                const float rest = atan2(un, -dn);
                const float ib = sqrt(un * un + dn * dn);  // 1 / b
                phiInf = phin + rest + (1.0 - cos(rest)) * ib * (1.0 + 1.4726216 * ib);
            }
            const float3 out = cos(phiInf) * e1 + sin(phiInf) * e2;
            const float4 behind = background(out, u, s, scene, dome);
            return half4(float4(behind.rgb * trans + glowSum, behind.a * trans));
        }
        if (!thin && !glow) {  // nothing but the bend: no need for the path's points
            uu = un, du = dn, phi = phin;
            continue;
        }
        const float3 p = (cos(phin) * e1 + sin(phin) * e2) / un;
        if (thin) {
            const float a = dot(prev, u.discNormal.xyz), c = dot(p, u.discNormal.xyz);
            if (a * c <= 0.0 && a != c) {
                const float3 hit = mix(prev, p, a / (a - c));
                const float r = length(hit);
                if (r >= u.discInner && r <= u.discOuter) {
                    const float a = discOpacity(r, u);
                    glowSum += trans * a * discLight(hit, r, -normalize(p - prev), u, lut);
                    trans *= 1.0 - a;
                    if (trans <= 0.0) return half4(half3(glowSum), 0.0h);
                }
            }
        }
        if (glow) glowSum += trans * glowColour * glowEmissivity(1.0 / un, u) * length(p - prev);
        prev = p;
        uu = un;
        du = dn;
        phi = phin;
    }
    return half4(half3(glowSum), 0.0h);  // circling the photon sphere: dark
}
