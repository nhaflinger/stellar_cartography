#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace sc::data {

// Catalogue metadata for one star record (stars.info.tsv, row i = record i). Used by the detail
// panel; not needed for rendering.
struct StarInfo {
    int64_t hip = 0;               // 0 = none
    int64_t hd = 0;
    std::string name;              // IAU proper name
    std::string designation;       // e.g. "α CMa", "HIP 70890"
    std::string constellation;     // IAU 3-letter abbreviation
    std::string spectralType;      // as catalogued, e.g. "A0m...", "M2Iab:"
    float appMag = NAN;            // as seen from Earth (V for Hipparcos)
    std::string alias;             // engine only: another name to search by (an exoplanet: "Ran b")
    double raDeg = NAN, decDeg = NAN;
};

// Loads stars.info.tsv. Returns an empty vector if the file does not exist (older builds).
std::vector<StarInfo> loadStarInfo(const std::string& path);

}  // namespace sc::data
