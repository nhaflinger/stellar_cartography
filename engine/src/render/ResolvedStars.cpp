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

}  // namespace

void ResolvedStars::update(const View& view, const data::StarCatalog& cat, float saturation, const SpriteModel& sprites) {
    entries_.clear();
    instances_.clear();
    suppress_ = {};
    if (cat.physics.empty() || view.height == 0) return;

    const double pixelAngle = double(view.fovY) / double(view.height);
    const double minAngle = settings.minDiskPixels * pixelAngle;

    // Linear scan: fine for Hipparcos-sized catalogs. Gaia-scale builds will query the octree.
    for (uint32_t i = 0; i < cat.stars.size(); ++i) {
        const auto& s = cat.stars[i];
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
        float fade = smoothstep(settings.minDiskPixels, settings.diskFadeInPixels, e.diskPixels);
        // Hand-over from point to disk.
        //
        // A saturated sprite (peak P, Gaussian exp(-6 r^2) over radius R) shows white out to where
        // P*keep*exp(-6 r^2) ~ W (W ~ 2.3 is white after tone mapping): r = R sqrt(ln(P keep / W) / 6),
        // so at full strength its white core has radius coreR. The star's visible size is the larger
        // of that core and the disk, and must only grow as the camera approaches (and only shrink as
        // it recedes). So the sprite stays at full strength until the disk has grown to the core's
        // size, then fades while the disk grows to twice that: fading keep geometrically from 1 to
        // W/P shrinks the core as sqrt(1 - handoff), always inside the growing disk. (Starting the
        // fade earlier, while the disk was still small, made the star shrink and then grow again
        // on the way in, and swell when backing away.) Until then the disk is drawn under the
        // sprite, at least as bright as the glow around it, so it does not show.
        const float spriteR = std::max(sprites.radiusPx(s.absMag, float(e.distancePc)), settings.minDiskPixels * 4.0f);
        const float white = 2.3f, lnRatio = std::log(SC_STAR_PEAK / white);
        const float coreR = spriteR * std::sqrt(lnRatio / 6.0f);
        float handoff = smoothstep(std::log(coreR), std::log(2.0f * coreR), std::log(e.diskPixels));
        float keep = std::exp(-lnRatio * handoff) * (1.0f - smoothstep(0.8f, 1.0f, handoff));
        // Sprite brightness just outside the disk edge: the disk must be at least that bright.
        float r = e.diskPixels / spriteR;
        float glowAtEdge = SC_STAR_PEAK * keep * std::exp(-6.0f * r * r);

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
        // Darkest limb is ~0.22 of the centre: stay above the surrounding glow everywhere, so the
        // disk never shows as a dark spot; its shading emerges as the glow around it fades.
        inst.surfaceRadiance = settings.surfaceRadiance + glowAtEdge / 0.22f;
        inst.coronaStrength = settings.coronaStrength;
        inst.seed = float(e.index % 997) * 0.731f;
        instances_.push_back(inst);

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
