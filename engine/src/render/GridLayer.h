#pragma once

#include <cstdint>
#include <vector>

#include "data/StarCatalog.h"
#include "render/LineRenderer.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

// Orientation aids in the Galactic plane (b = 0) through the Sun:
//  - distance rings in a 1-2-5 sequence that fade in and out with zoom
//  - spokes every 30 degrees of Galactic longitude, labelled at the rim
//  - a Sun marker, and drop lines from labelled stars down to the plane
class GridLayer {
public:
    bool enabled = true;
    bool dropLines = true;

    // zoomScale: the camera's working distance (orbit distance), which picks the ring scale.
    void draw(const View& view, double zoomScale, const data::StarCatalog& catalog,
              const std::vector<uint32_t>& labelledStars, const std::vector<float>& labelOpacity, LineRenderer& lines,
              TextRenderer& text) const;

    // Extra code points used by grid text, for the font atlas.
    static std::vector<uint32_t> codepoints();
};

}  // namespace sc
