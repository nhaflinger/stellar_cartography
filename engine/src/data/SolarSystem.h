#pragma once

// The Sun's planets, dwarf planets, small bodies and moons, from solar_system.tsv
// (spec: docs/data-format.md). Propagates each body's orbital elements to a date and gives its
// position and orientation in the engine's frame (heliocentric Galactic).

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"

namespace sc::data {

constexpr double kAuKm = 149597870.7;
constexpr double kAuPc = 4.84813681109536e-6;  // parsecs per AU
constexpr double kJ2000Jd = 2451545.0;

// A 3x3 rotation, rows applied to column vectors: out = m * v.
struct DMat3 {
    double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    DVec3 operator*(const DVec3& v) const {
        return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
                m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
    }
    DMat3 operator*(const DMat3& o) const;
    DVec3 column(int c) const { return {m[0][c], m[1][c], m[2][c]}; }
    static DMat3 fromColumns(const DVec3& a, const DVec3& b, const DVec3& c);
};

// ICRS (equatorial) to Galactic, A_G' (the pipeline's coords.A_G).
extern const DMat3 kIcrsToGalactic;

struct Rgb8 {
    uint8_t r = 180, g = 180, b = 180;
};

struct Planet;

struct Body {
    std::string id, name, kind, category, parentId;
    int parent = -1;            // index of the body it orbits; -1 = the Sun
    // Orbiting the Sun: the elements are the orbit of this body + its moons' barycentre. A moon:
    // the elements are its orbit about its parent system's barycentre (Pluto's small moons).
    bool barycentric = false;
    std::vector<int> moons;     // indices of bodies orbiting this one

    // Orbital elements at epochJd and their rates per day (angles in degrees, a in AU).
    double epochJd = kJ2000Jd;
    double a = 0, e = 0, incl = 0, node = 0, peri = 0, meanAnom = 0;
    double aRate = 0, eRate = 0, inclRate = 0, nodeRate = 0, periRate = 0, meanMotion = 0;
    DMat3 planeToGalactic;      // the elements' reference plane -> Galactic
    // A resonant moon's libration, added to the mean anomaly (degrees): sum over k = 1..3 of
    // libSin[k-1] sin(k w) + libCos[k-1] cos(k w), w = 2 pi (jd - epochJd) / libPeriod.
    double libPeriod = NAN, libSin[3] = {0, 0, 0}, libCos[3] = {0, 0, 0};
    bool hyperbolic() const { return e >= 1.0; }  // a < 0, meanAnom the hyperbolic mean anomaly

    double radiusKm = NAN, eqRadiusKm = NAN, massKg = NAN, albedo = NAN, absMag = NAN;
    double shapeKm[3] = {NAN, NAN, NAN};  // semi-axes / half-extents along body x, y, z (ellipsoid or mesh)
    std::string shapeFile;      // mesh in shapes/ (body-fixed km), drawn instead of the ellipsoid
    double rotPeriodH = NAN;
    bool hasPole = false;       // IAU rotation model
    double poleRa = 0, poleDec = 90, w0 = 0, wRate = 0;
    bool synchronous = false;
    std::string rotationModel;  // "IAU", "IAU (NAIF PCK)", "published pole and period", "approximate", ...

    Rgb8 color;
    std::string texture, nightTexture, cloudTexture, ringTexture;  // file names in textures/
    bool syntheticTexture = false;  // the map is illustrative (made from Pluto's and Triton's terrain)
    double ringInnerKm = NAN, ringOuterKm = NAN;
    float atmo[4] = {0, 0, 0, 0};  // rim colour (linear RGB) and strength
    std::string source;

    // An exoplanet (ExoPlanets): posAu is relative to its star, the star at record `host`.
    const Planet* planet = nullptr;
    int64_t host = -1;
    double lightLsun = 1.0;          // the luminosity lighting it (solar units)
    double lightRadiusKm = 695700.0; // and its star's radius
    float tint[3] = {1, 1, 1};       // multiplies an exoplanet's style map (its own shade, in its star's light)
    float glow = 0;                  // a glow map's strength (nightTexture is then the glow, shown everywhere)

    // Set by SolarSystem::update.
    DVec3 posAu;                // heliocentric Galactic, AU
    DVec3 baryAu;               // the barycentre of this body and its moons (= posAu if not barycentric)
    DMat3 orientation;          // body-fixed (x: prime meridian, z: north pole) -> Galactic

    bool isMoon() const { return parent >= 0; }
    bool ellipsoid() const { return !std::isnan(shapeKm[0]) && !std::isnan(shapeKm[1]) && !std::isnan(shapeKm[2]); }
    double radiusAu() const { return (std::isnan(radiusKm) ? 1.0 : radiusKm) / kAuKm; }
};

class SolarSystem {
public:
    // Loads solar_system.tsv from buildDir. Returns false (and stays empty) if it is missing.
    bool load(const std::string& buildDir);
    bool empty() const { return bodies_.empty(); }

    // Places every body on a date: jd = Julian date (TDB; UTC is within about a minute).
    void update(double jd);
    double jd() const { return jd_; }

    const std::vector<Body>& bodies() const { return bodies_; }
    const Body& body(size_t i) const { return bodies_[i]; }
    int find(const std::string& idOrName) const;  // -1 if none
    std::string texturePath(const std::string& file) const { return dir_ + "/textures/" + file; }
    std::string shapePath(const std::string& file) const { return dir_ + "/shapes/" + file; }

    DVec3 positionPc(size_t i) const { return bodies_[i].posAu * kAuPc; }
    // Position relative to the body's parent (AU, Galactic) at jd: one point of its orbit.
    DVec3 relativePosition(size_t i, double jd) const;
    // Points around the body's current osculating orbit, relative to its parent (AU, Galactic).
    std::vector<DVec3> orbit(size_t i, int segments) const;
    double orbitalPeriodDays(size_t i) const;  // NaN for a hyperbolic orbit

    // A body's position relative to its parent (AU, Galactic) at jd, from its elements alone.
    static DVec3 orbitPosition(const Body& b, double jd);

private:
    struct Elements {
        double a, e, incl, node, peri, M;
    };
    static Elements elementsAt(const Body& b, double jd);
    // Reference-plane coordinates (AU) at an eccentric anomaly (hyperbolic: the hyperbolic anomaly).
    static DVec3 inPlane(const Elements& el, double eccAnom);

    std::string dir_;
    std::vector<Body> bodies_;
    double jd_ = kJ2000Jd;
};

}  // namespace sc::data
