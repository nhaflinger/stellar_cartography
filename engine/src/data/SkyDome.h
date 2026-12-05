#pragma once

// The sky dome (sky_dome.scsk): the unresolved light of the stars fainter than the catalogue, as a
// Galactic longitude-latitude map of surface brightness and colour (docs/data-format.md).

#include <cstdint>
#include <string>
#include <vector>

namespace sc::data {

struct SkyDome {
    uint32_t width = 0, height = 0;  // texels; column 0 starts at l = 0, row 0 at b = -90 deg
    float magZero = 20.0f;           // surface brightness (V mag/arcsec^2) of a texel value of 1
    float magMin = 9.0f;             // the faintest catalogue limit it starts from (Gaia G)
    float emission[3] = {1, 0, 0};   // the hydrogen glow's colour (linear RGB, brightest channel 1)
    std::vector<uint16_t> rgba;      // half floats: RGB the faint stars (brightest channel = brightness), A the hydrogen glow

    bool load(const std::string& path);
    bool empty() const { return rgba.empty(); }
};

}  // namespace sc::data
