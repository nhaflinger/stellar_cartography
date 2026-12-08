#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sc::data {

// One SCST v1 record (docs/data-format.md). Also the GPU vertex layout.
struct StarRecord {
    float x, y, z;   // heliocentric Galactic, parsecs
    float absMag;
    uint8_t r, g, b; // sRGB-encoded hue
    uint8_t flags;
};
static_assert(sizeof(StarRecord) == 20, "StarRecord must match the SCST record size");

namespace StarFlag {
constexpr uint8_t NoDistance = 1 << 0;
constexpr uint8_t Sun = 1 << 1;
constexpr uint8_t Named = 1 << 2;
constexpr uint8_t EstimatedColor = 1 << 3;
constexpr uint8_t Variable = 1 << 4;
constexpr uint8_t Multiple = 1 << 5;
constexpr uint8_t Body = 1 << 6;  // engine only: a Solar System body appended after the stars (app/SolarBodies)
constexpr uint8_t BlackHole = 1 << 7;  // engine only: a black hole (app/BlackHoleSystems): dark, always named
}  // namespace StarFlag

// One SCPH v1 record (stars.phys): estimated physical parameters, same order as stars.
struct StarPhysics {
    float teffK;
    float radiusRsun;
    float luminosityLsun;
    float reserved;
};
static_assert(sizeof(StarPhysics) == 16, "StarPhysics must match the SCPH record size");

constexpr double kSolarRadiusPc = 2.25461e-8;

struct StarCatalog {
    std::string path;
    std::vector<StarRecord> stars;    // ascending absolute magnitude
    std::vector<StarPhysics> physics; // empty, or one per star
};

// Throws std::runtime_error on a missing or malformed file.
// Also loads stars.phys from the same directory when present.
StarCatalog loadStarCatalog(const std::string& path);

}  // namespace sc::data
