#pragma once

// Names of the sky's features that are not stars (sky_labels.tsv; docs/data-format.md): the
// Magellanic Clouds and other galaxies, large nebulae, supernova remnants and dark clouds. Each is
// a direction and an apparent size; the app names it on the sky dome.

#include <string>
#include <vector>

#include "core/Math.h"

namespace sc::data {

struct SkyFeature {
    std::string name, kind;  // kind: galaxy, nebula, remnant, dark
    DVec3 direction;         // unit, Galactic, from the Sun
    double sizeDeg = 0;      // apparent extent (major axis)
    bool always = false;     // named at any size (the galaxies)
};

class SkyLabels {
public:
    bool load(const std::string& buildDir);
    const std::vector<SkyFeature>& all() const { return all_; }

private:
    std::vector<SkyFeature> all_;
};

}  // namespace sc::data
