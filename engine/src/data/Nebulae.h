#pragma once

// Nearby nebulae, and the Magellanic Clouds, as image cards (nebulae.tsv, textures/neb_*.png;
// docs/data-format.md): each image at the object's distance and real size, facing the Sun, so it
// is exactly right from near Earth. Its texels are surface brightness in the sky dome's units.

#include <cmath>
#include <string>
#include <vector>

#include "core/Math.h"

namespace sc::data {

struct Nebula {
    std::string id, name, aliases, kind, simbadId;
    std::string texture;          // file in textures/
    std::string credit, licence, sourceUrl, distRef;
    std::string description;      // a few sentences about the object (may be empty)
    double raDeg = 0, decDeg = 0, distPc = 0;
    double widthArcmin = 0, heightArcmin = 0, northDeg = 0;
    float vmag = 0;
    float maxBoost = 0;           // the most a view held on it is stretched (0: the app's own limit)
    float exposePeak = 0;         // what the view held on it is exposed for: peak, or for a survey
                                  // card the dome's brightest glow under it, if brighter
    float peak = 0;               // a texel of 255 (sRGB), in the dome's units (10^(-0.4 (S - 20)))
    // In parsecs, Galactic: the card's centre, and half its width and height along the image's
    // right and up (as seen from the Sun); normal: the unit direction from the Sun.
    DVec3 center, halfRight, halfUp, normal;
    float texelArcsec = 0;        // the image's resolution: arcseconds per pixel (0 if unknown)
    // A galaxy (the Magellanic Clouds): far beyond travel, so C points the scope at it; it hides
    // none of the glow behind it (the dome already holds only the Milky Way's level there).
    bool galaxy = false;

    // Where a ray from eye along dir (unit) meets the card, as image coordinates u (right) and v
    // (down), 0..1 across the image; false if it misses the card's plane.
    bool cardUv(const DVec3& eye, const DVec3& dir, double& u, double& v) const;
    // How far into the card's elliptical window (u, v) is: 0 at the centre, 1 at the ellipse
    // touching the image's edges (the image shows fully within 0.75).
    static double windowRadius(double u, double v) { return std::hypot((u - 0.5) / 0.5, (v - 0.5) / 0.5); }
};

class Nebulae {
public:
    bool load(const std::string& buildDir);
    const std::vector<Nebula>& all() const { return all_; }
    bool empty() const { return all_.empty(); }

private:
    std::vector<Nebula> all_;
};

}  // namespace sc::data
