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

void ResolvedStars::update(const View& view, const data::StarCatalog& cat, float saturation, const StarLightModel& lights) {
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
        const float radiance = std::max(settings.surfaceRadiance, light / (0.8f * 3.14159265f * e.diskPixels * e.diskPixels));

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
