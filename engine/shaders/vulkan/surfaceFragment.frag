#version 460
#extension GL_GOOGLE_include_directive : require
#include "Common.glsl"
#define SURFACE_IO in
#include "Surface.glsl"

// Port of surfaceFragment (Surface.metal): the disk (limb darkening, granulation, sunspots,
// faculae) and, for cool stars, the chromosphere, prominences and corona above the limb. See
// Surface.metal for the physics behind each part.

FRAGMENT_BUFFER(kSurfBufUniforms) readonly buffer Uniforms { SurfaceUniforms u; };
FRAGMENT_BUFFER(kSurfBufInstances) readonly buffer Instances { SurfaceInstance insts[]; };
FRAGMENT_TEXTURE(0) uniform texture3D gran;

layout(location = 0) out vec4 outColor;

float granTap(vec3 p) { return texture(sampler3D(gran, sLinearMipRepeat), p).r; }
float granTap(vec3 p, float bias) { return texture(sampler3D(gran, sLinearMipRepeat), p, bias).r; }

vec3 rotateAbout(vec3 v, vec3 a, vec2 cs) {
    const float c = cs.x, s = cs.y;
    return v * c + cross(a, v) * s + a * dot(a, v) * (1.0 - c);
}

void main() {
    const uint iid = vIid;
    const vec3 D = normalize(vRel);
    const vec3 C = vCenter;
    const float R = vRadius;
    const float dC = length(C);
    const float b = dot(D, C);                       // distance along the ray to closest approach
    const float perp = sqrt(max(dot(C, C) - b * b, 0.0));
    const float ang = atan(perp, b);                 // angle between this ray and the star centre
    const float angR = asin(min(R / dC, 1.0));       // angular radius of the disk

    // Anti-aliased disk edge, one pixel wide.
    const float cov = clamp((angR - ang) / u.pixelAngle + 0.5, 0.0, 1.0) * vFade;

    vec3 rgb = vec3(0.0);
    if (cov > 0.0) {
        const float t = b - sqrt(max(R * R - perp * perp, 0.0));
        const vec3 N = normalize(D * t - C);
        const float mu = saturate(dot(N, -D));
        // Limb darkening, steepened (^1.2) as film contrast would.
        const vec3 limb = pow(max(1.0 - vLimb * (1.0 - mu), 0.0), vec3(1.2));

        const vec3 A = vAxis;
        const vec3 Nl = rotateAbout(N, A, vSpinCS);  // the star's rotating frame

        // Granulation, cross-faded between two offsets that jump while their weight is zero.
        float g = 1.0;
        if (vGranContrast * vGranVisible > 0.0) {
            const vec3 oA = vGranOffA, oB = vGranOffB;
            const vec3 q = Nl * vGranScale;
            const float bias = vGranBlur;
            const float tA = granTap(q + oA, bias) - 0.5, tB = granTap(q + oB, bias) - 0.5;
            float tg = vGranW.x * tA + vGranW.y * tB;
            // A finer layer at half weight breaks up the cell pattern's regularity.
            if (vGranFine > 0.0)
                tg = (tg + 0.5 * vGranFine * (granTap(q * 2.7 + oA.zxy, bias) - 0.5)) *
                     inversesqrt(1.0 + 0.25 * vGranFine * vGranFine);
            g = 1.0 + vGranContrast * vGranVisible * tg / 0.2;
        }

        // Sunspots and faculae.
        float spotMul = 1.0, umbraAmt = 0.0, penMax = 0.0, fac = 0.0;
        const int nSpots = int(insts[iid].spotCount);
        // Ragged edges scale distances by at most 1 +- 0.175: only pixels within 3 r / 0.825 of
        // a spot need the noise tap.
        bool near = false;
        for (int i = 0; i < nSpots && !near; ++i)
            near = length(N - vec3(insts[iid].spots[i][0], insts[iid].spots[i][1], insts[iid].spots[i][2])) <
                   3.64 * insts[iid].spots[i][3];
        if (near) {
            const float ragged = granTap(Nl * 1.3 + 0.37) - 0.5;
            for (int i = 0; i < nSpots; ++i) {
                const vec3 S = vec3(insts[iid].spots[i][0], insts[iid].spots[i][1], insts[iid].spots[i][2]);
                const float r = insts[iid].spots[i][3];
                const float d = length(N - S) * (1.0 + 0.35 * ragged);
                if (d > 3.0 * r) continue;
                const float pen = 1.0 - smoothstep(0.8 * r, 1.05 * r, d);
                const float umb = 1.0 - smoothstep(0.32 * r, 0.48 * r, d);
                spotMul = min(spotMul, mix(mix(1.0, 0.72, pen), 0.2, umb));
                umbraAmt = max(umbraAmt, umb);
                penMax = max(penMax, pen);
                fac = max(fac, (1.0 - smoothstep(r, 3.0 * r, d)) * (1.0 - pen));
            }
        }
        g = mix(g, 1.0, penMax);  // no granules in a spot
        // Faculae show toward the limb; weak on very active (M dwarf) stars.
        const float facBright = fac > 0.0 ? 1.0 + (vBeltLat < 0.0 ? 0.15 : 0.6) * fac * pow(1.0 - mu, 1.5) : 1.0;
        const vec3 umbraTint = mix(vec3(1.0), vec3(1.0, 0.78, 0.55), umbraAmt * 0.8);  // cooler, redder
        rgb = vColor * vRadiance * limb * g * spotMul * facBright * umbraTint * cov;
    }

    // ---- above the limb ----
    const float x = ang / max(angR, 1e-12);  // distance from the centre, in stellar radii
    if (x > 1.0) {
        const float outer = 1.0 - smoothstep(2.0, 2.5, x);
        if (vGranContrast <= 0.0) {
            const float k = vCorona * exp(-(x - 1.0) * 2.5) / (x * x) * outer;
            rgb += vColor * vRadiance * k * (1.0 - cov);
        } else {
            const float resolved = smoothstep(4.0, 30.0, angR / u.pixelAngle);
            const vec3 A = vAxis;
            const vec3 dirQ = normalize(D * b - C);  // from the centre toward this point of sky
            const float h = x - 1.0;                 // height above the limb, radii
            // Position angle, needed only near the limb (chromosphere, prominences).
            float phi = 0.0;
            const float promTop = insts[iid].promTop + 2.1 * u.pixelAngle / angR;  // + 3 minimum strand widths
            if (h < max(0.04, promTop)) {
                const vec3 Cn = C / dC;
                const vec3 e1 = normalize(cross(Cn, abs(Cn.z) < 0.99 ? vec3(0, 0, 1) : vec3(1, 0, 0)));
                const vec3 e2 = cross(e1, Cn);
                phi = atan(dot(dirQ, e2), dot(dirQ, e1));
            }
            const float cyc = saturate(vActivity / 0.85);  // 0 at activity minimum, 1 at maximum

            // Corona: brightness from the direction alone, so its structure runs radially.
            const vec3 dirL = rotateAbout(dirQ, A, vSpinCS);
            const float s1 = granTap(dirL * 1.1 + vSeed * 0.1, 3.0) - 0.5;
            const float m = clamp(0.85 + 1.3 * s1, 0.35, 2.0);  // gentle streamers
            const float eq = 1.0 - abs(dot(dirQ, A));
            const float shape = mix(0.25 + 0.75 * eq * eq, 1.0, cyc);
            // Steep (~x^-6, like the inner K corona); streamers fall off slower (~x^-4).
            const float k = vCorona * shape * m * exp2(-(6.0 - 2.0 * saturate(m - 0.8)) * log2(x)) * outer;
            const vec3 corona = mix(vColor, vec3(1.0), 0.65) * k;

            // Chromosphere: red (H-alpha) light right above the limb, broken into spicules.
            float chromo = 0.0;
            if (h < 0.04) {
                const float spic = granTap(vec3(cos(phi), sin(phi), 0.0) * 9.0 + vSeed) - 0.5;
                chromo = 0.13 * exp(-h / 0.006) * (1.0 + 1.5 * spic);
            }

            // Prominences: loops of H-alpha gas seen in profile near the limb (see Surface.metal).
            float prom = 0.0;
            const int nProms = h < promTop ? int(insts[iid].promCount) : 0;
            const float minThick = 0.7 * u.pixelAngle / angR;  // radii: keep strands >= ~1.5 px wide
            for (int i = 0; i < nProms; ++i) {
                const float a = insts[iid].proms[i][3], H = insts[iid].proms[i][4];
                const float strength = insts[iid].proms[i][5], nseed = insts[iid].proms[i][6];
                const int strands = int(insts[iid].proms[i][7]);
                float du = phi - insts[iid].proms[i][0];  // position angle precomputed on the CPU
                du -= 6.2831853 * floor(du / 6.2831853 + 0.5);
                const float thick = max(0.09 * a + 0.002, minThick);
                if (abs(du) > 1.5 * a + 3.0 * thick || h > 1.3 * H + 3.0 * thick) continue;
                const float along = atan(h / H, du / a);  // 0..pi from one foot to the other
                const float side = fract(nseed * 0.618) < 0.5 ? -1.0 : 1.0;  // which way the strands lean

                // Fine threads: noise cells ~a/10 wide, stretched ~8x along the height.
                const float th = granTap(vec3(du * 0.7 / a, h * 0.09 / a, nseed * 1.3));
                const float threads = saturate(0.45 + 3.5 * (th - 0.5));
                // Haze under the arch, its top frayed into wisps where the threads are bright.
                const float q0 = length(vec2(du / a, h / H));
                prom += strength * 0.45 * threads * threads * (1.0 - smoothstep(0.7, 1.0 + 0.65 * threads, q0));

                const float n0 = granTap(vec3(along * 1.3, nseed, 0.3)) - 0.5;  // shared coarse octave
                for (int ks = 0; ks < strands; ++ks) {
                    const float fk = float(ks);
                    const float ak = a * (1.0 - 0.16 * fk), Hk = H * (1.0 - 0.2 * fk + 0.1 * fk * fk);
                    // Each strand's feet shifted sideways, so the loops interleave. Distance to the
                    // ellipse, to first order: (q - 1) / |grad q|.
                    const vec2 p = vec2((du - side * 0.22 * a * fk) / ak, h / Hk);
                    const float q = length(p);
                    const float gq = length(vec2(p.x / ak, p.y / Hk)) / max(q, 1e-4);
                    const float dist = (q - 1.0) / max(gq, 1e-4);
                    if (abs(dist) > 3.0 * thick) continue;
                    const float n1 = granTap(vec3(along * 2.9 + fk * 1.7, nseed + fk * 2.3, 0.7)) - 0.5;
                    const float n2 = granTap(vec3(along * 6.1 + fk * 0.9, fk * 3.1 + nseed, 1.9)) - 0.5;
                    const float vary = saturate(0.75 + 2.8 * (n0 + 0.5 * n1 + 0.25 * n2));
                    prom += strength * vary * mix(1.0, threads, 0.45) * (1.0 - 0.25 * fk) * exp(-dist * dist / (thick * thick));
                }
            }
            const vec3 kHalpha = vec3(1.0, 0.30, 0.38);
            rgb += vRadiance * resolved * (1.0 - cov) * (corona + kHalpha * (chromo + 0.45 * prom));
        }
    }
    // Opaque only once the star's point has faded out.
    outColor = vec4(min(rgb, 60000.0), cov * smoothstep(0.9, 1.0, vFade));
}
