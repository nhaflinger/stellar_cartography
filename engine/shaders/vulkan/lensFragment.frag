#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"

// Port of lensFragment (Lens.metal): a black hole's gravitational lensing and its accretion flow,
// a full-screen pass over the finished HDR scene. See Lens.metal for the physics; lengths in
// Schwarzschild radii, the hole at the origin.

FRAGMENT_BUFFER(0) readonly buffer Uniforms { LensUniforms u; };
FRAGMENT_BUFFER(1) readonly buffer Sky { SkyUniforms s; };
FRAGMENT_TEXTURE(0) uniform texture2D scene;
FRAGMENT_TEXTURE(1) uniform texture2D dome;
FRAGMENT_TEXTURE(2) uniform texture2D lut;

layout(location = 0) out vec4 outColor;

// The sky dome's light in direction d, for rays that leave off screen.
vec3 domeLight(vec3 d) {
    const float l = atan(d.y, d.x) * (0.5 / M_PI_F);
    const vec2 tc = vec2(fract(l), asin(clamp(d.z, -1.0, 1.0)) / M_PI_F + 0.5);
    const vec4 t = textureLod(sampler2D(dome, sDome), tc, 1.0);
    vec3 col = t.rgb * s.starlight + t.a * s.emission.rgb * s.emission.w;
    const float L = max(max(col.r, col.g), col.b);
    if (s.contrast != 1.0 && L > 0.0) col *= pow(L / s.contrastRef, s.contrast - 1.0);
    col *= s.gain;
    const float peak = max(max(col.r, col.g), col.b);
    const float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = max(mix(vec3(luma), col, s.saturation), 0.0);
    col *= peak / max(max(max(col.r, col.g), col.b), 1e-12);
    return min(col * s.scale, 60000.0);
}

// The light arriving from direction d: the scene where d is on screen (faded into the dome
// toward the screen's edge), else the dome.
vec4 background(vec3 d) {
    const vec4 c = u.viewProj * vec4(d, 1.0);
    vec4 onScreen = vec4(0.0);
    float w = 0.0;
    if (c.w > 0.0) {
        const vec2 ndc = c.xy / c.w;
        const float edge = max(abs(ndc.x), abs(ndc.y));
        w = 1.0 - smoothstep(0.94, 1.0, edge);
        if (w > 0.0) onScreen = texture(sampler2D(scene, sLinearClamp), vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5));
    }
    if (w >= 1.0) return onScreen;
    return vec4(mix(domeLight(d), onScreen.rgb, w), onScreen.a * w);
}

vec3 blackbody(float t) {
    const float x = (log(max(t, 1.0)) / log(10.0) - u.lutMinLog) / (u.lutMaxLog - u.lutMinLog);
    return texture(sampler2D(lut, sLinearClamp), vec2(clamp(x, 0.0, 1.0), 0.5)).rgb;
}

// A thin disc's light where a ray meets it at p (radius r), k: the light's direction of travel.
vec3 discLight(vec3 p, float r, vec3 k) {
    const float x = u.discInner / r;
    const float f = pow(x, 0.75) * pow(max(1.0 - sqrt(x), 0.0), 0.25) / 0.48781;
    const vec3 v = normalize(cross(u.discNormal.xyz, p));
    const float beta = min(sqrt(0.5 / max(r - 1.0, 0.5)), 0.95);
    const float doppler = sqrt(1.0 - beta * beta) / (1.0 - beta * dot(v, k));
    const float g = doppler * sqrt(max(1.0 - 1.0 / r, 0.0));
    const float I = (g * f) * (g * f);
    const float radiance = u.discRadiance * (I < 1.0 ? I : 1.0 + log(I));
    return blackbody(u.discTemp * f * g) * radiance;
}

// Where the segment p0 + dir t (0 < t < tMax) crosses the disc between its edges.
bool discHit(vec3 p0, vec3 dir, float tMax, out vec3 p, out float r) {
    p = vec3(0.0);
    r = 0.0;
    const vec3 n = u.discNormal.xyz;
    const float denom = dot(dir, n);
    if (abs(denom) < 1e-7) return false;
    const float t = -dot(p0, n) / denom;
    if (!(t > 0.0 && t < tMax)) return false;
    p = p0 + dir * t;
    r = length(p);
    return r >= u.discInner && r <= u.discOuter;
}

float discOpacity(float r) { return 1.0 - smoothstep(0.6 * u.discOuter, u.discOuter, r); }

float glowEmissivity(float r) {
    const float q = r / u.discOuter;
    return u.discRadiance / (r * r) * exp(-q * q) * (1.0 - smoothstep(0.5 * u.marchImpact, u.marchImpact, r));
}

void main() {
    const vec2 uv = gl_FragCoord.xy / vec2(u.viewportWidth, u.viewportHeight);
    const vec3 d = normalize(mix(mix(u.rayCorner[2].xyz, u.rayCorner[3].xyz, uv.x),
                                 mix(u.rayCorner[0].xyz, u.rayCorner[1].xyz, uv.x), uv.y));
    const vec3 o = u.eye.xyz;
    const float r0 = length(o);
    const vec3 e1 = o / r0;
    const float cosPsi = dot(d, e1);
    const vec3 perp = d - cosPsi * e1;
    const float sinPsi = length(perp);
    const float b = r0 * sinPsi / sqrt(max(1.0 - 1.0 / r0, 1e-6));
    const bool thin = u.discNormal.w == SC_LENS_DISC_THIN;
    const bool glow = u.discNormal.w == SC_LENS_DISC_GLOW;

    if (b > u.marchImpact) {
        // Weak field: one bend, at the closest approach, to second order.
        const float alpha = (1.0 + max(-cosPsi, -1.0)) / b * (1.0 + 1.4726216 / b);
        const float tStar = -dot(o, d);
        const vec3 pc = tStar > 0.0 ? o + d * tStar : o;
        const vec3 toward = -normalize(pc - d * dot(pc, d) + 1e-9);
        const vec3 dOut = normalize(d * cos(alpha) + toward * sin(alpha));
        vec3 light = vec3(0.0);
        float trans = 1.0;
        if (thin) {
            vec3 p;
            float r;
            if (tStar > 0.0 && discHit(o, d, tStar, p, r)) {
                const float a = discOpacity(r);
                light += a * discLight(p, r, -d);
                trans *= 1.0 - a;
            }
            if (trans > 0.0 && discHit(pc, dOut, 1e30, p, r)) {
                const float a = discOpacity(r);
                light += trans * a * discLight(p, r, -dOut);
                trans *= 1.0 - a;
            }
            if (trans <= 0.0) {
                outColor = vec4(light, 0.0);
                return;
            }
        }
        const vec4 behind = alpha * u.eye.w < 0.05 ? texelFetch(sampler2D(scene, sLinearClamp), ivec2(gl_FragCoord.xy), 0)
                                                   : background(dOut);
        outColor = vec4(behind.rgb * trans + light, behind.a * trans);
        return;
    }

    // Strong field: the photon's orbit u(phi) in its plane.
    if (sinPsi < 1e-6) {
        outColor = cosPsi < 0.0 ? vec4(0.0) : background(d);
        return;
    }
    const vec3 e2 = perp / sinPsi;
    float uu = 1.0 / r0, du = -uu * cosPsi / sinPsi, phi = 0.0;
    vec3 prev = o;
    vec3 glowSum = vec3(0.0);
    float trans = 1.0;
    const vec3 glowColour = glow ? blackbody(u.discTemp) : vec3(0.0);
    const int steps = int(u.maxSteps);
    for (int i = 0; i < steps; ++i) {
        const float h = clamp(u.stepAngle / (3.0 * uu), u.stepAngle, 8.0 * u.stepAngle);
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
        if (un >= 1.0) {  // through the horizon: the shadow
            outColor = vec4(glowSum, 0.0);
            return;
        }
        if (un <= 0.0 || (un < 0.25 / u.marchImpact && dn < 0.0)) {
            float phiInf = phi + h * uu / max(uu - un, 1e-12);
            if (un > 0.0) {
                const float rest = atan(un, -dn);
                const float ib = sqrt(un * un + dn * dn);
                phiInf = phin + rest + (1.0 - cos(rest)) * ib * (1.0 + 1.4726216 * ib);
            }
            const vec4 behind = background(cos(phiInf) * e1 + sin(phiInf) * e2);
            outColor = vec4(behind.rgb * trans + glowSum, behind.a * trans);
            return;
        }
        if (!thin && !glow) {
            uu = un, du = dn, phi = phin;
            continue;
        }
        const vec3 p = (cos(phin) * e1 + sin(phin) * e2) / un;
        if (thin) {
            const float a = dot(prev, u.discNormal.xyz), c = dot(p, u.discNormal.xyz);
            if (a * c <= 0.0 && a != c) {
                const vec3 hit = mix(prev, p, a / (a - c));
                const float r = length(hit);
                if (r >= u.discInner && r <= u.discOuter) {
                    const float op = discOpacity(r);
                    glowSum += trans * op * discLight(hit, r, -normalize(p - prev));
                    trans *= 1.0 - op;
                    if (trans <= 0.0) {
                        outColor = vec4(glowSum, 0.0);
                        return;
                    }
                }
            }
        }
        if (glow) glowSum += trans * glowColour * glowEmissivity(1.0 / un) * length(p - prev);
        prev = p;
        uu = un;
        du = dn;
        phi = phin;
    }
    outColor = vec4(glowSum, 0.0);  // circling the photon sphere: dark
}
