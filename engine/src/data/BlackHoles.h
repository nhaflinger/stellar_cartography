#pragma once

// Black holes (black_holes.tsv, sc-pipeline enrich --only blackholes): Gaia DR4's dormant black
// holes with their luminous companions' orbits, X-ray binaries with measured masses, and
// Sagittarius A*. Positions in parsecs, heliocentric Galactic.

#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"

namespace sc::data {

enum class BlackHoleKind { Dormant, XRay, Supermassive };
// The accretion flow drawn around it: none (dormant), a thin disc (bright while the X-ray source
// is active, dim in quiescence), or Sgr A*'s faint hot glow.
enum class Disc { None, Quiet, Active, Faint };

constexpr double kSchwarzschildKmPerSolarMass = 2.953250;  // 2GM/c^2 for one solar mass

struct BlackHole {
    std::string id, name, aliases, ref, notes, companionType, gaiaDr4;
    BlackHoleKind kind = BlackHoleKind::Dormant;
    Disc disc = Disc::None;
    double raDeg = 0, decDeg = 0, l = 0, b = 0, distPc = 0;
    DVec3 barycentre;           // parsecs
    DVec3 east, north;          // the sky's east and north there (unit, Galactic): the orbit's frame
    double mass = 0, massLo = NAN, massHi = NAN;  // solar masses
    double companionMass = NAN;
    // The luminous companion (Gaia's): drawn as a star on its orbit.
    float companionAbsMag = NAN, companionTeff = NAN, companionRadiusRsun = NAN;
    uint8_t companionRgb[3] = {255, 255, 255};
    // The orbit (the companion's about the black hole; Gaia's give all of it, the X-ray
    // binaries a period and inclination).
    double periodD = NAN, ecc = 0, inclDeg = NAN, omegaDeg = 0, nodeDeg = 0, tPeriJd = NAN, aAu = NAN;
    double discOuterAu = NAN;

    bool hasCompanion() const { return kind == BlackHoleKind::Dormant && std::isfinite(companionAbsMag); }
    bool hasOrbit() const { return std::isfinite(periodD) && std::isfinite(aAu) && std::isfinite(inclDeg); }
    double schwarzschildKm() const { return mass * kSchwarzschildKmPerSolarMass; }
    double schwarzschildPc() const;

    // The orbit at Julian date jd: the black hole's and its companion's positions (parsecs),
    // both about the barycentre. Without an orbit both are the barycentre.
    void place(double jd, DVec3& hole, DVec3& companion) const;
    // The orbit's (and so the disc's) unit normal, along its angular momentum; the line of
    // sight's perpendicular if the orbit's orientation is unknown.
    DVec3 orbitNormal() const;
};

class BlackHoles {
public:
    bool load(const std::string& buildDir);
    const std::vector<BlackHole>& all() const { return all_; }
    bool empty() const { return all_.empty(); }

private:
    std::vector<BlackHole> all_;
};

}  // namespace sc::data
