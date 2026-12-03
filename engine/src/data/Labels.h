#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sc::data {

struct StarLabel {
    uint32_t index = 0;          // record index in stars.scst
    std::string name;            // IAU proper name, may be empty
    std::string designation;     // e.g. "α CMa", "HIP 70890", may be empty
    std::string constellation;
    std::string spectralType;
    float distPc = 0;
    float appMag = 0;            // as seen from Earth
};

// Loads labels.tsv written by the pipeline (docs/data-format.md). Throws on a missing file.
std::vector<StarLabel> loadLabels(const std::string& path);

}  // namespace sc::data
