#pragma once

// Exoplanets as bodies around their stars, drawn and visited like the Solar System's.
//
// Real: each planet's size (or the estimate from its mass), its orbit's size, eccentricity and
// period, and the inclination of its orbit to our line of sight where measured (a transiting
// planet's orbit is seen edge-on from Earth). Unknown, so illustrative: the orientation of the
// orbit around the line of sight, the direction of periastron and the planet's place on its orbit
// on a date. Those come from fixed seeds (the star's name for the system's plane, so a system's
// planets share it; the planet's name for the rest). Surfaces are the style map of the planet's
// class (exoplanet_styles.tsv), turned and shaded per planet.

#include <string>
#include <unordered_map>
#include <vector>

#include "data/SolarSystem.h"
#include "data/StarCatalog.h"
#include "data/StarExtras.h"

namespace sc::data {

class ExoPlanets {
public:
    // Builds a body for every planet whose star is in the catalogue and whose size and orbit are
    // known (or estimated), with the styles in buildDir/exoplanet_styles.tsv. Returns false (and
    // stays empty) without the styles.
    bool build(const std::string& buildDir, const StarExtras& extras, const StarCatalog& catalog);
    bool empty() const { return bodies_.empty(); }
    size_t size() const { return bodies_.size(); }

    // Places every planet on date jd (relative to its star).
    void update(double jd);

    const std::vector<Body>& bodies() const { return bodies_; }
    const Body& body(size_t i) const { return bodies_[i]; }
    DVec3 hostPc(size_t i) const { return hostPc_[i]; }
    DVec3 positionPc(size_t i) const { return hostPc_[i] + bodies_[i].posAu * kAuPc; }
    double periodDays(size_t i) const { return 360.0 / bodies_[i].meanMotion; }
    // The other planets of the same star (indices), sorted by orbit size.
    std::vector<size_t> siblings(size_t i) const;

private:
    struct Style {
        std::string texture, glowTexture;
        float glow = 0, albedo = 0.3f;
        float atmo[4] = {0, 0, 0, 0};
        Rgb8 color;
    };
    std::vector<Body> bodies_;
    std::vector<DVec3> hostPc_;
    std::vector<double> obliquity_, spinPhase_;  // per planet: illustrative axial tilt, map turn (radians)
    std::unordered_multimap<int64_t, size_t> byHost_;
};

}  // namespace sc::data
