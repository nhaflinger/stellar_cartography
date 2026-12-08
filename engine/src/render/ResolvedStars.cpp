#include "render/ResolvedStars.h"

#include <algorithm>
#include <cmath>

namespace sc {

namespace {

float smoothstep(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

// What a star's visible surface is like, from its temperature, radius and luminosity. Rules of
// thumb from stellar physics; how they are drawn is in shaders/metal/Surface.metal.
struct SurfaceTraits {
    float logg;            // surface gravity, cgs
    float convective;      // 1 = convective envelope (granulation, spots), 0 = radiative (hot stars)
    float cellFraction;    // granule size / stellar radius
    float contrast;        // granulation rms contrast
    double lifetime;       // granule lifetime, real seconds
    float blur;            // texture mip bias, softens cell edges
    float limb[3];         // limb-darkening coefficient, R G B
    float activity;        // spot coverage 0..1 at the peak of the activity cycle
    float spotLife;        // typical spot lifetime, days
    float period;          // displayed rotation period, seconds
};

SurfaceTraits surfaceTraits(const data::StarPhysics& ph, bool active) {
    SurfaceTraits t{};
    const float teff = std::clamp(ph.teffK > 0 ? ph.teffK : 5772.0f, 2000.0f, 50000.0f);
    const float R = std::max(ph.radiusRsun, 0.01f), L = std::max(ph.luminosityLsun, 1e-5f);
    // Mass from the main-sequence mass-luminosity relation; for giants it overestimates, but
    // gravity is dominated by the radius there.
    const float M = std::clamp(std::pow(L, 1.0f / 3.5f), 0.08f, 30.0f);
    t.logg = 4.438f + std::log10(M) - 2.0f * std::log10(R);
    // Stars hotter than ~7,000 K (A type and up) have radiative envelopes: no convection cells.
    t.convective = 1.0f - smoothstep(6800.0f, 7800.0f, teff);
    // Granules are ~10 pressure scale heights across; H ~ T / g. The Sun's are ~1,000 km
    // (0.0015 radii); red supergiants have a handful of giant cells across the disk.
    t.cellFraction = std::clamp(0.0015f * (teff / 5772.0f) * std::pow(10.0f, 4.438f - t.logg), 2e-4f, 0.25f);
    // Contrast ~13% in the Sun, more in low-gravity giants.
    // Giants' larger cells are not much more contrasted, and the disk centre now sits past the
    // tone knee, where strong contrast clips bright cells to white.
    t.contrast = t.convective * std::clamp(0.13f + 0.015f * (4.438f - t.logg), 0.08f, 0.16f);
    // Giants' cells are diffuse (soft, broad lanes); dwarfs' granules have sharp lanes.
    t.blur = std::clamp(0.5f * (3.5f - t.logg), 0.0f, 2.5f);
    // Granules live ~10 minutes on the Sun (lifetime ~ size / convective speed); a red
    // supergiant's giant cells, months to years. Real time: the Sun's boil slowly as you watch,
    // Betelgeuse's change from one visit to the next.
    t.lifetime = std::clamp(600.0 * std::pow(double(t.cellFraction) / 0.0015, 2.0), 120.0, 4e7);
    // Limb darkening (linear coefficient): ~0.6 in V for the Sun, stronger for cooler stars and
    // in blue light, weaker for hot stars.
    const float uV = std::clamp(0.62f + 0.28f * (5772.0f / teff - 1.0f), 0.30f, 0.85f);
    t.limb[0] = uV * 0.8f;
    t.limb[1] = uV;
    t.limb[2] = std::min(uV * 1.25f, 0.95f);
    // Spots need a convective envelope; active stars are covered in them; giants show few.
    const bool giant = t.logg < 3.5f;
    t.activity = t.convective * (giant ? 0.08f : active ? 0.9f : 0.85f);
    // Spots live days to weeks on the Sun, months on active M dwarfs, longer on giants.
    t.spotLife = giant ? 300.0f : active ? 60.0f : 12.0f;
    // Rotation shown speeded up so features drift visibly: hot stars spin fast, active dwarfs
    // fast, Sun-like stars moderately, giants slowly.
    t.period = teff > 7000.0f ? 60.0f : giant ? 600.0f : active ? 100.0f : 240.0f;
    return t;
}

struct V3 {
    double x, y, z;
};
V3 operator*(V3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
double dot3(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross3(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 norm3(V3 a) { return a * (1.0 / std::sqrt(std::max(dot3(a, a), 1e-30))); }
V3 rotateAbout(V3 v, V3 a, double ang) {
    double c = std::cos(ang), s = std::sin(ang);
    return v * c + cross3(a, v) * s + a * (dot3(a, v) * (1.0 - c));
}

float hash01(uint32_t x);
// A hash of several integers, 0..1.
float hashN(uint32_t a, uint32_t b, uint32_t c, uint32_t d = 0) {
    return hash01(a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du ^ d * 0x27D4EB2Fu);
}

float hash01(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return float(x) / 4294967295.0f;
}

}  // namespace

// Sunspots and prominences of one star on a given date, listed in the instance (see
// SurfaceInstance). Each of 20 spot slots (8 for prominences) holds a succession of features: a
// new one, with new position, size and presence, every lifetime (staggered per slot), so they
// turn over one by one across days to months of the calendar. Spot numbers follow the activity
// (which includes the cycle); Sun-like stars get spot pairs in the belt of the cycle, very active
// stars big single spots at any latitude. Spots on the far side and prominences away from the
// limb are left out.
void ResolvedStars::addSpotsAndProminences(SurfaceInstance& inst, const Entry& e, double days, float spotLife) const {
    inst.spotCount = 0;
    inst.promCount = 0;
    if (inst.activity <= 0.0f) return;
    const V3 A{inst.axisX, inst.axisY, inst.axisZ};
    const V3 B1 = norm3(cross3(A, std::fabs(A.z) < 0.9 ? V3{0, 0, 1} : V3{1, 0, 0}));
    const V3 B2 = cross3(A, B1);
    const V3 toCam = norm3(V3{-e.rel.x, -e.rel.y, -e.rel.z});
    const bool wide = inst.beltLat < 0.0f;
    const uint32_t id = e.index;
    auto place = [&](float lat, float lon) {
        V3 local = (B1 * std::cos(lon) + B2 * std::sin(lon)) * std::cos(lat) + A * std::sin(lat);
        return rotateAbout(local, A, inst.spin);
    };
    auto latitude = [&](float h) {
        return wide ? std::asin(2.0f * h - 1.0f)
                    : (h < 0.5f ? -1.0f : 1.0f) * (inst.beltLat + 0.12f * (2.0f * std::fmod(h * 7.31f, 1.0f) - 1.0f));
    };

    struct Spot { V3 s; float r; };
    std::vector<Spot> spots;
    for (uint32_t i = 0; i < 20; ++i) {
        const double life = spotLife * (0.6 + 0.8 * hashN(id, i, 1));
        const double age = days / life + hashN(id, i, 2);
        const uint32_t k = uint32_t(int64_t(std::floor(age)));
        const float f = float(age - std::floor(age));
        if (hashN(id, i, 3, k) > inst.activity) continue;
        float r = wide ? 0.03f + 0.07f * hashN(id, i, 6, k) : 0.012f + 0.03f * hashN(id, i, 6, k);
        r *= smoothstep(0.0f, 0.1f, f) * (1.0f - smoothstep(0.3f, 1.0f, f));  // grows fast, decays slowly
        if (r < 0.003f) continue;
        const V3 S = place(latitude(hashN(id, i, 4, k)), 6.2831853f * hashN(id, i, 5, k));
        if (dot3(S, toCam) < -float(r)) continue;  // wholly on the far side
        spots.push_back({S, r});
        if (!wide) {  // Sun-like: a smaller following spot behind the leader
            const V3 E = norm3(cross3(A, S));
            spots.push_back({norm3(S - E * (2.6 * r)), 0.75f * r});
        }
    }
    std::sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b) { return a.r > b.r; });
    for (const Spot& sp : spots) {
        if (inst.spotCount >= SC_MAX_SPOTS) break;
        float* o = inst.spots[int(inst.spotCount++)];
        o[0] = float(sp.s.x), o[1] = float(sp.s.y), o[2] = float(sp.s.z), o[3] = sp.r;
    }

    // Prominences: footpoints in the belts, shown in profile when near the limb; they turn over
    // over a few weeks. More near activity maximum.
    const float cyc = std::clamp(inst.activity / 0.85f, 0.0f, 1.0f);
    for (uint32_t i = 0; i < 8 && inst.promCount < SC_MAX_PROMS; ++i) {
        const double life = 2.0 * spotLife * (0.6 + 0.8 * hashN(id, i + 40, 1));
        const double age = days / life + hashN(id, i + 40, 2);
        const uint32_t k = uint32_t(int64_t(std::floor(age)));
        const float f = float(age - std::floor(age));
        if (hashN(id, i + 40, 3, k) > 0.3f + 0.7f * cyc) continue;
        const V3 F = place(latitude(hashN(id, i + 40, 4, k)) * (wide ? 1.0f : 1.4f), 6.2831853f * hashN(id, i + 40, 5, k));
        const float vis = 1.0f - smoothstep(0.3f, 0.55f, float(std::fabs(dot3(F, toCam))));
        const float env = smoothstep(0.0f, 0.1f, f) * (1.0f - smoothstep(0.6f, 1.0f, f));
        if (vis * env <= 0.0f) continue;
        const float h3 = hashN(id, i + 40, 6, k);
        float* o = inst.proms[int(inst.promCount++)];
        o[0] = float(F.x), o[1] = float(F.y), o[2] = float(F.z);
        o[3] = 0.026f + 0.04f * h3;                                   // half-span between the feet, radians
        o[4] = o[3] * (0.6f + 0.8f * hashN(id, i + 40, 7, k));       // arch height, radii
        o[5] = vis * env;                                             // strength
        o[6] = float(k % 997u) * 0.37f + inst.seed;                   // noise seed
        o[7] = hashN(id, i + 40, 8, k) < 0.5f ? 2.0f : 3.0f;          // nested strands
    }
}

void ResolvedStars::update(const View& view, const data::StarCatalog& cat, float saturation, const StarLightModel& lights,
                           double timeSeconds, double days) {
    days_ = days;
    entries_.clear();
    instances_.clear();
    suppress_ = {};
    bloomDisks_ = {};
    if (cat.physics.empty() || view.height == 0) return;

    const double pixelAngle = double(view.fovY) / double(view.height);
    const double minAngle = settings.minDiskPixels * pixelAngle;

    // Linear scan: fine for Hipparcos-sized catalogs. Gaia-scale builds will query the octree.
    for (uint32_t i = 0; i < cat.stars.size(); ++i) {
        const auto& s = cat.stars[i];
        if (s.flags & data::StarFlag::Body) continue;  // planets and moons are not stars
        double r = cat.physics[i].radiusRsun * data::kSolarRadiusPc;
        DVec3 rel = DVec3(double(s.x), double(s.y), double(s.z)) - view.eye;
        double d2 = dot(rel, rel);
        if (r * r < d2 * minAngle * minAngle) continue;  // angular radius below threshold (small-angle)
        double d = std::sqrt(d2);
        if (d <= r * 1.0001) continue;                   // camera inside the star: skip
        float px = float(std::asin(std::min(r / d, 1.0)) / pixelAngle);
        entries_.push_back({i, r, d, px, rel});
    }
    std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) { return a.diskPixels > b.diskPixels; });
    if (entries_.size() > SC_MAX_RESOLVED) entries_.resize(SC_MAX_RESOLVED);

    for (const Entry& e : entries_) {
        const auto& s = cat.stars[e.index];
        DVec3 rel = DVec3(double(s.x), double(s.y), double(s.z)) - view.eye;
        // Hand-over from point to disk, conserving light.
        //
        // Far away a star is a point a pixel or two across carrying its light (StarLightModel),
        // and its glow comes from the bloom pass, which only sees light. So as long as the disk
        // carries the same total light as the point, the star (and its glow) looks the same
        // whichever is drawn: the two are cross-faded while the disk's radius grows from 1.5 to 3 pixels,
        // about the point's own size. The disk's radiance is that light spread over its area
        // (limb-darkened mean ~0.8 of the centre): very bright while small, it falls as the disk
        // grows, holding the total light (and the glow) steady, until it reaches the display
        // radiance surfaceRadiance; from there the disk shows its shading and its light grows
        // with its area. So the star's light, and its glow, only ever grow on the way in.
        float fade = smoothstep(settings.minDiskPixels, settings.diskFadeInPixels, e.diskPixels);
        float keep = 1.0f - fade;
        const float light = lights.energy(s.absMag, float(e.distancePc));
        // Once the disk is well resolved (10-40 px), its radiance settles to the display value,
        // so close up the surface is exposed to show its shading rather than clipping to white.
        // The star exposure ([ ]) scales that display value too, as it scales the points (the
        // auto-gain does not: it only keeps the starfield readable at every zoom).
        const float display = settings.surfaceRadiance * lights.exposure;
        const float conserving = std::max(display, light / (0.8f * 3.14159265f * e.diskPixels * e.diskPixels));
        const float radiance = std::lerp(conserving, display, smoothstep(10.0f, 40.0f, e.diskPixels / view.pixelScale));

        float c[3] = {srgbToLinear(s.r / 255.0f), srgbToLinear(s.g / 255.0f), srgbToLinear(s.b / 255.0f)};
        float luma = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
        for (float& v : c) v = std::max(luma + (v - luma) * saturation, 0.0f);
        float mx = std::max({c[0], c[1], c[2], 1e-4f});
        for (float& v : c) v /= mx;

        SurfaceInstance inst{};
        inst.centerX = float(rel.x);
        inst.centerY = float(rel.y);
        inst.centerZ = float(rel.z);
        inst.radius = float(e.radiusPc);
        inst.colorR = c[0];
        inst.colorG = c[1];
        inst.colorB = c[2];
        inst.fade = fade;
        inst.surfaceRadiance = radiance;
        // Shown much brighter than a real corona beside an uneclipsed disk: a deliberate choice.
        // Active stars have bright coronae; giants' are weak.
        {
            const data::StarPhysics& ph = cat.physics[e.index];
            const bool cool = ph.teffK < 7200.0f;
            const float logg = 4.438f + std::log10(std::clamp(std::pow(std::max(ph.luminosityLsun, 1e-5f), 1.0f / 3.5f), 0.08f, 30.0f)) -
                               2.0f * std::log10(std::max(ph.radiusRsun, 0.01f));
            const bool actv = e.index < active.size() && active[e.index];
            inst.coronaStrength = cool ? settings.coronaStrength * (actv ? 1.4f : 1.0f) * (logg < 3.5f ? 0.15f : 1.0f)
                                       : settings.hotGlow;
        }
        inst.seed = float(e.index % 997) * 0.731f;
        const bool act = e.index < active.size() && active[e.index];
        const SurfaceTraits tr = surfaceTraits(cat.physics[e.index], act);
        inst.granScale = 1.0f / (16.0f * tr.cellFraction);  // the texture tile holds 16 cells across
        inst.limbR = tr.limb[0];
        inst.limbG = tr.limb[1];
        inst.limbB = tr.limb[2];
        inst.granContrast = tr.contrast;
        // Activity cycle. The Sun: Solar Cycle 25 began at the December 2019 minimum (J2000
        // day ~7288); 11 years, rising to maximum in ~40% of the cycle; spots start at ~30 deg
        // latitude and drift toward the equator (the butterfly diagram). Other stars: their own
        // 5-20 year cycle at a random phase, spots at a fixed belt; very active stars barely
        // cycle, with spots at all latitudes.
        const bool sun = (s.flags & data::StarFlag::Sun) != 0;
        const double period = sun ? 4018.0 : 365.25 * (5.0 + 15.0 * hash01(e.index * 7u + 3u));
        const double phase0 = sun ? 7288.0 : period * hash01(e.index * 7u + 4u);
        const double cyc = std::fmod(std::fmod((days - phase0) / period, 1.0) + 1.0, 1.0);
        const float rise = smoothstep(0.0f, 0.4f, float(cyc)) * (1.0f - smoothstep(0.4f, 1.0f, float(cyc)));
        inst.activity = tr.activity * (act ? 0.7f + 0.3f * rise : 0.05f + 0.95f * rise);
        inst.beltLat = act ? -1.0f : float((30.0 - 22.0 * cyc) * 3.14159265358979 / 180.0);
        inst.spotLifeDays = tr.spotLife;
        // Granule turnover phase from the date (seconds since J2000 / lifetime), wrapped to keep
        // float precision; the shader hashes its integer part.
        inst.granPhase = float(std::fmod(days * 86400.0 / tr.lifetime + double(inst.seed), 1000.0));
        inst.granBlur = tr.blur;
        // Rotation axis: random per star (uniform on the sphere); spin from the clock.
        const float z = 2.0f * hash01(e.index * 2u + 1u) - 1.0f, phi = 6.2831853f * hash01(e.index * 2u + 2u);
        const float rxy = std::sqrt(std::max(0.0f, 1.0f - z * z));
        inst.axisX = rxy * std::cos(phi);
        inst.axisY = rxy * std::sin(phi);
        inst.axisZ = z;
        if (s.flags & data::StarFlag::Sun) {  // the Sun's real pole: RA 286.13, Dec +63.87 (l 94.5, b 22.8)
            inst.axisX = -0.0716f;
            inst.axisY = 0.9193f;
            inst.axisZ = 0.3870f;
        }
        inst.spin = float(std::fmod(timeSeconds * 6.283185307 / double(tr.period) + 6.283185307 * hash01(e.index + 77u), 6.283185307));
        addSpotsAndProminences(inst, e, days, tr.spotLife);
        // Each prominence's position angle on the sky, once per frame rather than per pixel: the
        // same frame (e1, e2) the shader builds around the direction to the star.
        {
            const float cx = inst.centerX, cy = inst.centerY, cz = inst.centerZ;
            const float cl = std::sqrt(cx * cx + cy * cy + cz * cz);
            const V3 Cn{cx / cl, cy / cl, cz / cl};
            const V3 up = std::fabs(Cn.z) < 0.99f ? V3{0, 0, 1} : V3{1, 0, 0};
            V3 e1{Cn.y * up.z - Cn.z * up.y, Cn.z * up.x - Cn.x * up.z, Cn.x * up.y - Cn.y * up.x};
            const float l1 = std::sqrt(dot3(e1, e1));
            e1 = {e1.x / l1, e1.y / l1, e1.z / l1};
            const V3 e2{e1.y * Cn.z - e1.z * Cn.y, e1.z * Cn.x - e1.x * Cn.z, e1.x * Cn.y - e1.y * Cn.x};
            inst.promTop = 0.0f;
            for (int i = 0; i < int(inst.promCount); ++i) {
                float* o = inst.proms[i];
                const V3 F{o[0], o[1], o[2]};
                o[0] = std::atan2(dot3(F, e2), dot3(F, e1));
                // The shader's own bound: 1.3 H + 3 strand thicknesses (0.09 a + 0.002, at least
                // ~1.5 px, which the shader adds itself).
                inst.promTop = std::max(inst.promTop, 1.3f * o[4] + 3.0f * (0.09f * o[3] + 0.002f));
            }
        }
        instances_.push_back(inst);

        // Glare by real surface brightness, coming in as the disk resolves (while it is small,
        // its drawn radiance already carries the point's full light).
        {
            const float teff = cat.physics[e.index].teffK > 0 ? cat.physics[e.index].teffK : 5772.0f;
            const float sb = std::clamp((teff / 5772.0f) * (teff / 5772.0f), 0.3f, 4.0f);
            const float boost = 1.0f + (settings.glowBoost * sb - 1.0f) * fade * smoothstep(10.0f, 40.0f, e.diskPixels / view.pixelScale);
            Vec4 c = view.viewProj * Vec4{float(e.rel.x), float(e.rel.y), float(e.rel.z), 1.0f};
            if (boost > 1.0f && c.w > 0.0f) {
                float* o = bloomDisks_.disk[int(bloomDisks_.count)];
                o[0] = c.x / c.w * 0.5f + 0.5f;
                o[1] = 0.5f - c.y / c.w * 0.5f;
                o[2] = e.diskPixels / float(view.height);
                o[3] = boost;
                bloomDisks_.count += 1.0f;
            }
        }

        uint32_t k = suppress_.count++;
        suppress_.index[k] = e.index;
        suppress_.keep[k] = keep;
    }
}

bool ResolvedStars::occludes(const DVec3& rel, uint32_t starIndex) const {
    double dist = length(rel);
    if (dist <= 0) return false;
    DVec3 u = rel * (1.0 / dist);
    for (const Entry& e : entries_) {
        if (e.index == starIndex || e.distancePc >= dist) continue;
        double t = dot(e.rel, u);
        if (t <= 0) continue;
        DVec3 off = e.rel - u * t;
        if (dot(off, off) < e.radiusPc * e.radiusPc) return true;
    }
    return false;
}

float ResolvedStars::diskPixels(uint32_t starIndex) const {
    for (const Entry& e : entries_)
        if (e.index == starIndex) return e.diskPixels;
    return 0.0f;
}

}  // namespace sc
