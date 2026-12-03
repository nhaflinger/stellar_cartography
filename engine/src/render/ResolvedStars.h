#pragma once

#include <cstdint>
#include <vector>

#include "ShaderShared.h"
#include "data/StarCatalog.h"
#include "render/Photometry.h"
#include "render/View.h"

namespace sc {

struct ResolvedStarSettings {
    float minDiskPixels = 1.5f;     // disk radius at which a star starts to resolve
    float diskFadeInPixels = 3.0f;  // disk fully opaque at this radius
    float surfaceRadiance = 1.3f;   // HDR radiance of the disk centre (display normalisation)
    float coronaStrength = 0.06f;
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

    // sprites: the star brightness model, to size each star's (saturated) sprite. The sprite's
    // white core shrinks onto the growing disk, and the disk is always at least as bright as the
    // glow around it, so the bright point turns into the disk without a visible switch (or a dark
    // spot).
    void update(const View& view, const data::StarCatalog& catalog, float saturation, const SpriteModel& sprites);

    const std::vector<SurfaceInstance>& instances() const { return instances_; }
    const StarSuppressList& suppress() const { return suppress_; }
    const std::vector<Entry>& entries() const { return entries_; }

    // Disk radius in pixels if the star is currently resolved, else 0.
    float diskPixels(uint32_t starIndex) const;

    // True if a point at rel (eye-relative, parsecs) is hidden behind one of the resolved disks.
    // starIndex is excluded, so a star never hides itself.
    bool occludes(const DVec3& rel, uint32_t starIndex) const;

    ResolvedStarSettings settings;

private:
    std::vector<Entry> entries_;
    std::vector<SurfaceInstance> instances_;
    StarSuppressList suppress_{};
};

}  // namespace sc
