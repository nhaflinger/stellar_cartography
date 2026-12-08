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
    float3 limb [[flat]];
    float3 axis [[flat]];
    float granScale [[flat]];
    float granContrast [[flat]];
    float beltLat [[flat]];
    float2 spinCS [[flat]];  // cos, sin of -spin: the rotation into the star's turning frame
    float activity [[flat]];
    float granBlur [[flat]];
    // Granulation, per star rather than per pixel: the two cross-faded texture offsets, their
    // weights (normalised to keep the contrast), and the finest layer's weight (0 once its
    // cells are under ~1.5 px, where the mipmaps average it away anyway).
    float3 granOffA [[flat]];
    float3 granOffB [[flat]];
    float2 granW [[flat]];
    float granFine [[flat]];
    float granVisible [[flat]];  // 0 once the cells are under ~half a pixel: they only alias into noise
    uint iid [[flat]];
};

static float hash3(float3 p) {
    p = fract(p * 0.3183099 + 0.1);
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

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

    // Cover the corona out to 2.5 angular radii (capped short of 90 degrees): at x^-6 it is
    // invisible by ~2.2 radii, and the wider glare comes from bloom.
    float angR = asin(min(s.radius / dist, 0.9999));
    float outer = min(angR * 2.5, 1.45);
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
    o.limb = float3(s.limbR, s.limbG, s.limbB);
    o.axis = float3(s.axisX, s.axisY, s.axisZ);
    o.granScale = s.granScale;
    o.granContrast = s.granContrast;
    o.beltLat = s.beltLat;
    o.spinCS = float2(cos(-s.spin), sin(-s.spin));
    o.activity = s.activity;
    o.granBlur = s.granBlur;
    {
        float ph = s.granPhase;
        float fa = fract(ph), ka = floor(ph), kb = floor(ph + 0.5);
        o.granOffA = float3(hash3(float3(ka, s.seed, 1.1)), hash3(float3(2.3, ka, s.seed)), hash3(float3(s.seed, 3.7, ka)));
        o.granOffB = float3(hash3(float3(kb, s.seed, 5.9)), hash3(float3(6.1, kb, s.seed)), hash3(float3(s.seed, 7.3, kb)));
        float wA = 1.0 - abs(2.0 * fa - 1.0), wB = 1.0 - wA;
        o.granW = float2(wA, wB) / sqrt(wA * wA + wB * wB);
        float finePx = angR / u.pixelAngle / (16.0 * 2.7 * max(s.granScale, 1e-6));
        o.granFine = smoothstep(1.5, 3.0, finePx);
        // Cell size on screen at the disk centre. Red dwarfs' granules (~1e-4 of the radius) stay
        // far below a pixel except when skimming the surface; then the taps are skipped.
        float cellPx = angR / u.pixelAngle / (16.0 * max(s.granScale, 1e-6));
        o.granVisible = smoothstep(0.5, 1.0, cellPx);
    }
    o.iid = iid;
    return o;
}

// ---- surface detail ------------------------------------------------------------------
//
// Everything on the disk is in the star's own rotating frame (the surface normal turned back by
// the spin angle about the rotation axis), so features rotate with the star.
//   Limb darkening   I = 1 - u (1 - mu) per channel; u from temperature (ResolvedStars).
//   Granulation      a tileable 3D cell texture (StarRenderer) sampled at the star's granule
//                    scale; mipmapping averages it away once granules are smaller than a pixel.
//                    Two samples at jumping offsets are cross-faded, so granules come and go
//                    on their real lifetime (granPhase, from the date): ~10 minutes on the Sun,
//                    months on a red supergiant.
//   Sunspots         listed per star by the CPU (ResolvedStars::addSpotsAndProminences: they
//                    turn over on the calendar and follow the activity cycle). Here each is a
//                    dark umbra in a lighter penumbra, with ragged edges.
//   Faculae          bright patches round spots, visible towards the limb.
//   Above the limb   chromosphere, prominences and corona (see below), cool stars only.

constexpr sampler kGran(filter::linear, mip_filter::linear, address::repeat);


static float3 rotateAbout(float3 v, float3 a, float2 cs) {
    float c = cs.x, s = cs.y;
    return v * c + cross(a, v) * s + a * dot(a, v) * (1.0 - c);
}

fragment half4 surfaceFragment(SurfaceOut in [[stage_in]], constant SurfaceUniforms& u [[buffer(kSurfBufUniforms)]],
                               const device SurfaceInstance* insts [[buffer(kSurfBufInstances)]],
                               texture3d<half> gran [[texture(0)]]) {
    const device SurfaceInstance& si = insts[in.iid];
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
        // Limb darkening, steepened (^1.2) as film contrast would: the sRGB display lifts the
        // physical ~40% limb to ~66% of the centre, which reads as a flat disk.
        float3 limb = pow(max(1.0 - in.limb * (1.0 - mu), 0.0), 1.2);

        const float3 A = in.axis;
        const float3 Nl = rotateAbout(N, A, in.spinCS);  // the star's rotating frame

        // Granulation, cross-faded between two offsets that jump while their weight is zero.
        float g = 1.0;
        if (in.granContrast * in.granVisible > 0.0) {
            const float3 oA = in.granOffA, oB = in.granOffB;
            float3 q = Nl * in.granScale;
            const bias b(in.granBlur);
            float tA = float(gran.sample(kGran, q + oA, b).r) - 0.5, tB = float(gran.sample(kGran, q + oB, b).r) - 0.5;
            float t = in.granW.x * tA + in.granW.y * tB;
            // A finer layer at half weight breaks up the cell pattern's regularity (skipped once
            // its cells are too small to see).
            if (in.granFine > 0.0)
                t = (t + 0.5 * in.granFine * (float(gran.sample(kGran, q * 2.7 + oA.zxy, b).r) - 0.5)) *
                    rsqrt(1.0 + 0.25 * in.granFine * in.granFine);
            g = 1.0 + in.granContrast * in.granVisible * t / 0.2;
        }

        // Sunspots and faculae.
        float spotMul = 1.0, umbraAmt = 0.0, penMax = 0.0, fac = 0.0;
        const int nSpots = int(si.spotCount);
        // Ragged edges scale distances by at most 1 +- 0.175: only pixels within 3 r / 0.825 of
        // a spot need the noise tap.
        bool near = false;
        for (int i = 0; i < nSpots && !near; ++i)
            near = length(N - float3(si.spots[i][0], si.spots[i][1], si.spots[i][2])) < 3.64 * si.spots[i][3];
        if (near) {
            const float ragged = float(gran.sample(kGran, Nl * 1.3 + 0.37).r) - 0.5;
            for (int i = 0; i < nSpots; ++i) {
                const float3 S = float3(si.spots[i][0], si.spots[i][1], si.spots[i][2]);
                const float r = si.spots[i][3];
                float d = length(N - S) * (1.0 + 0.35 * ragged);
                if (d > 3.0 * r) continue;
                float pen = 1.0 - smoothstep(0.8 * r, 1.05 * r, d);
                float umb = 1.0 - smoothstep(0.32 * r, 0.48 * r, d);
                spotMul = min(spotMul, mix(mix(1.0, 0.72, pen), 0.2, umb));
                umbraAmt = max(umbraAmt, umb);
                penMax = max(penMax, pen);
                fac = max(fac, (1.0 - smoothstep(r, 3.0 * r, d)) * (1.0 - pen));
            }
        }
        g = mix(g, 1.0, penMax);                                // no granules in a spot
        // Faculae show toward the limb; weak on very active (M dwarf) stars.
        float facBright = fac > 0.0 ? 1.0 + (in.beltLat < 0.0 ? 0.15 : 0.6) * fac * pow(1.0 - mu, 1.5) : 1.0;
        float3 umbraTint = mix(float3(1.0), float3(1.0, 0.78, 0.55), umbraAmt * 0.8);  // cooler, redder
        rgb = in.color * in.radiance * limb * g * spotMul * facBright * umbraTint * cov;
    }

    // ---- above the limb --------------------------------------------------------------
    // Cool (convective) stars: a thin red chromosphere with spicules, prominences standing on the
    // limb, and a pearly corona with radial streamers. Hot stars: only a faint glow. Fades in once
    // the disk is ~30 px across, so none of it flickers on small disks.
    float x = ang / max(angR, 1e-12);          // distance from the centre, in stellar radii
    if (x > 1.0) {
        const float outer = 1.0 - smoothstep(2.0, 2.5, x);
        if (in.granContrast <= 0.0) {
            float k = in.corona * exp(-(x - 1.0) * 2.5) / (x * x) * outer;
            rgb += in.color * in.radiance * k * (1.0 - cov);
        } else {
            const float resolved = smoothstep(4.0, 30.0, angR / u.pixelAngle);
            const float3 A = in.axis;
            const float3 dirQ = normalize(D * b - C);  // from the centre toward this point of sky
            const float h = x - 1.0;                   // height above the limb, radii
            // Position angle, needed only near the limb (chromosphere, prominences).
            float phi = 0.0;
            const float promTop = si.promTop + 2.1 * u.pixelAngle / angR;  // + 3 minimum strand widths
            if (h < max(0.04, promTop)) {
                const float3 Cn = C / dC;
                const float3 e1 = normalize(cross(Cn, abs(Cn.z) < 0.99 ? float3(0, 0, 1) : float3(1, 0, 0)));
                const float3 e2 = cross(e1, Cn);
                phi = atan2(dot(dirQ, e2), dot(dirQ, e1));
            }
            const float cyc = saturate(in.activity / 0.85);  // 0 at activity minimum, 1 at maximum

            // Corona: brightness from the direction alone, so its structure runs radially
            // (streamers). Coarse streamers plus fine rays; confined toward the equator near
            // activity minimum, round at maximum.
            const float3 dirL = rotateAbout(dirQ, A, in.spinCS);
            float s1 = float(gran.sample(kGran, dirL * 1.1 + in.seed * 0.1, bias(3.0)).r) - 0.5;
            float m = clamp(0.85 + 1.3 * s1, 0.35, 2.0);  // gentle streamers
            float eq = 1.0 - abs(dot(dirQ, A));
            float shape = mix(0.25 + 0.75 * eq * eq, 1.0, cyc);
            // Steep (~x^-6, like the inner K corona); streamers fall off slower (~x^-4).
            float k = in.corona * shape * m * exp2(-(6.0 - 2.0 * saturate(m - 0.8)) * log2(x)) * outer;
            float3 corona = mix(in.color, float3(1.0), 0.65) * k;

            // Chromosphere: a few thousand km of red (H-alpha) light right above the limb,
            // broken into spicules.
            float chromo = 0.0;
            if (h < 0.04) {  // exp(-h / 0.006) is < 0.2% beyond
                float spic = float(gran.sample(kGran, float3(cos(phi), sin(phi), 0.0) * 9.0 + in.seed).r) - 0.5;
                chromo = 0.13 * exp(-h / 0.006) * (1.0 + 1.5 * spic);
            }

            // Prominences: loops of H-alpha gas arching between two footpoints in the spot belts,
            // seen in profile when near the limb; they turn over every few weeks. Each is 2-3
            // interleaved strands, each a glowing tube along a half-ellipse (half-span a, height
            // H) in the (position angle, height) plane, which near the limb is close to the true
            // shape, over a faint haze of fine vertical threads that frays out above the loop.
            // Brightness along a strand is a cascade of noise octaves (each twice as fine and half
            // as strong). Up to 8 texture taps, only in pixels inside a prominence's bounds.
            float prom = 0.0;
            const int nProms = h < promTop ? int(si.promCount) : 0;  // none reach this high
            const float minThick = 0.7 * u.pixelAngle / angR;  // radii: keep strands >= ~1.5 px wide
            for (int i = 0; i < nProms; ++i) {
                const float a = si.proms[i][3], H = si.proms[i][4], strength = si.proms[i][5], nseed = si.proms[i][6];
                const int strands = int(si.proms[i][7]);
                float du = phi - si.proms[i][0];  // position angle precomputed on the CPU
                du -= 6.2831853 * floor(du / 6.2831853 + 0.5);
                const float thick = max(0.09 * a + 0.002, minThick);
                if (abs(du) > 1.5 * a + 3.0 * thick || h > 1.3 * H + 3.0 * thick) continue;
                const float along = atan2(h / H, du / a);  // 0..pi from one foot to the other
                const float side = fract(nseed * 0.618) < 0.5 ? -1.0 : 1.0;  // which way the strands lean

                // Fine threads: noise cells ~a/10 wide, stretched ~8x along the height.
                const float th = float(gran.sample(kGran, float3(du * 0.7 / a, h * 0.09 / a, nseed * 1.3)).r);
                const float threads = saturate(0.45 + 3.5 * (th - 0.5));
                // Haze under the arch, its top frayed into wisps where the threads are bright.
                const float q0 = length(float2(du / a, h / H));
                prom += strength * 0.45 * threads * threads * (1.0 - smoothstep(0.7, 1.0 + 0.65 * threads, q0));

                const float n0 = float(gran.sample(kGran, float3(along * 1.3, nseed, 0.3)).r) - 0.5;  // shared coarse octave
                for (int k = 0; k < strands; ++k) {
                    const float fk = float(k);
                    const float ak = a * (1.0 - 0.16 * fk), Hk = H * (1.0 - 0.2 * fk + 0.1 * fk * fk);
                    // Each strand's feet shifted sideways, so the loops interleave rather than
                    // nest concentrically. Distance to the ellipse, to first order: (q - 1) / |grad q|.
                    const float2 p = float2((du - side * 0.22 * a * fk) / ak, h / Hk);
                    const float q = length(p);
                    const float g = length(float2(p.x / ak, p.y / Hk)) / max(q, 1e-4);
                    const float dist = (q - 1.0) / max(g, 1e-4);
                    if (abs(dist) > 3.0 * thick) continue;
                    const float n1 = float(gran.sample(kGran, float3(along * 2.9 + fk * 1.7, nseed + fk * 2.3, 0.7)).r) - 0.5;
                    const float n2 = float(gran.sample(kGran, float3(along * 6.1 + fk * 0.9, fk * 3.1 + nseed, 1.9)).r) - 0.5;
                    const float vary = saturate(0.75 + 2.8 * (n0 + 0.5 * n1 + 0.25 * n2));
                    prom += strength * vary * mix(1.0, threads, 0.45) * (1.0 - 0.25 * fk) * exp(-dist * dist / (thick * thick));
                }
            }
            const float3 kHalpha = float3(1.0, 0.30, 0.38);
            rgb += in.radiance * resolved * (1.0 - cov) * (corona + kHalpha * (chromo + 0.45 * prom));
        }
    }
    // Opaque only once the star's point has faded out: during the cross-fade the disk must not
    // hide the point beneath it, or the two would carry less light than either alone.
    return half4(half3(min(rgb, 60000.0)), half(cov * smoothstep(0.9, 1.0, in.fade)));
}
