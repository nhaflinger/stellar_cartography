#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "ShaderShared.h"
#include "data/StarCatalog.h"
#include "render/Photometry.h"
#include "render/View.h"

namespace sc {

struct ResolvedStarSettings {
    float minDiskPixels = 1.5f;     // disk radius at which a star starts to resolve
    float diskFadeInPixels = 3.0f;  // disk fully opaque at this radius
    float surfaceRadiance = 2.0f;   // HDR radiance of the disk centre: into the tone shoulder, so the core runs hot toward white and falls off to the limb
    float coronaStrength = 0.015f;   // corona at the limb, relative to the disk centre (cool stars)
    float hotGlow = 0.015f;          // hot stars: a faint glow only (no hot corona to see)
    float glowBoost = 3.0f;          // bloom weight of a well-resolved Sun-like disk (BloomDisks);
                                     // scaled by surface brightness, ~(Teff / 5772)^2
};

// Each frame, finds the stars whose true angular size is large enough to be seen as disks,
// and produces the surface instances plus the list of point sprites to fade out.
class ResolvedStars {
public:
    struct Entry {
        uint32_t index;
        double radiusPc;
        double distancePc;
        float diskPixels;  // angular radius in pixels
        DVec3 rel;         // centre relative to the eye, parsecs
    };

    // lights: the star brightness model. Each disk carries the same total light as the star's
    // point, so the point turns into the disk (and its bloom glow stays put) without a visible switch.
    // timeSeconds (viewing time) drives rotation, speeded up for appeal. days, the date as days
    // since J2000.0, drives everything that changes on real timescales: granules turning over,
    // spots appearing and decaying over days to months, and activity cycles over years.
    void update(const View& view, const data::StarCatalog& catalog, float saturation, const StarLightModel& lights,
                double timeSeconds = 0.0, double days = 0.0);
    double days() const { return days_; }
    // Records from movingFirst on (black holes' companions) are placed by movingPosition: a float
    // record is several AU out at a kiloparsec, more than their orbits.
    uint32_t movingFirst = UINT32_MAX;
    std::function<DVec3(uint32_t)> movingPosition;

    const std::vector<SurfaceInstance>& instances() const { return instances_; }
    const StarSuppressList& suppress() const { return suppress_; }
    const BloomDisks& bloomDisks() const { return bloomDisks_; }
    const std::vector<Entry>& entries() const { return entries_; }

    // Disk radius in pixels if the star is currently resolved, else 0.
    float diskPixels(uint32_t starIndex) const;

    // True if a point at rel (eye-relative, parsecs) is hidden behind one of the resolved disks.
    // starIndex is excluded, so a star never hides itself.
    bool occludes(const DVec3& rel, uint32_t starIndex) const;

    ResolvedStarSettings settings;
    // Optional, one per star: 1 = magnetically active (flare star, BY Dra / RS CVn variable,
    // T Tauri, or an emission-line K/M dwarf): heavily spotted, fast rotating. Set by the app.
    std::vector<uint8_t> active;

private:
    DVec3 positionOf(uint32_t i, const data::StarRecord& s) const {
        return movingPosition && i >= movingFirst ? movingPosition(i) : DVec3(double(s.x), double(s.y), double(s.z));
    }
    void addSpotsAndProminences(SurfaceInstance& inst, const Entry& e, double days, float spotLife) const;

    std::vector<Entry> entries_;
    std::vector<SurfaceInstance> instances_;
    StarSuppressList suppress_{};
    BloomDisks bloomDisks_{};
    double days_ = 0;
};

}  // namespace sc
