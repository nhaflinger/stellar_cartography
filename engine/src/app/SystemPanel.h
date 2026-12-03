#pragma once

// The "system" panel (top left): what is in the selected star's system. Its companion stars
// (Washington Double Star pairs, with orbits from the Sixth Orbit Catalog) and its planets and
// planet candidates (NASA Exoplanet Archive, TESS, exoplanet.eu), with a top-down orbit diagram
// and the habitable zone. Hidden when the star has neither.

#include <cstdint>
#include <vector>

#include "data/StarCatalog.h"
#include "data/StarExtras.h"
#include "data/StarInfo.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

struct SystemPanelInput {
    uint32_t index = 0;
    const data::StarCatalog* catalog = nullptr;
    const std::vector<data::StarInfo>* info = nullptr;  // may be empty
    const data::StarExtras* extras = nullptr;
};

class SystemPanel {
public:
    // True if there is anything to show for this star.
    bool has(const SystemPanelInput& in) const;
    // Screen area the panel covers ({0,0,0,0} when hidden).
    ScreenRect region(const TextRenderer& text, const View& view, const SystemPanelInput& in) const;
    void draw(TextRenderer& text, const View& view, const SystemPanelInput& in) const;

    // Code points the panel's fixed text uses.
    static std::vector<uint32_t> codepoints();

private:
    ScreenRect layout(TextRenderer* out, const TextRenderer& text, const View& view, const SystemPanelInput& in) const;
};

// The Sun's planets (not in the exoplanet catalogues), for the Sun's system panel.
const std::vector<data::Planet>& solarSystemPlanets();

}  // namespace sc
