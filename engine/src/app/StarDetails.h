#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "data/StarCatalog.h"
#include "data/StarExtras.h"
#include "data/StarInfo.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

// What kind of star this is, for the detail panel. Taken from the catalogued luminosity class when
// there is one, otherwise inferred from the star's position on the HR diagram.
struct StarClassification {
    char spectralClass = 0;     // O B A F G K M (or other letters, 0 = unknown)
    std::string luminosityClass;  // "V", "III", "Iab", "D" ... (empty = unknown)
    std::string kind;           // e.g. "Main-sequence star", "Red giant"
    std::string explanation;    // one or two sentences for a general audience
    std::string hrPosition;     // e.g. "On the main sequence (lower end)"
    bool inferred = false;      // kind came from the HR position, not the spectral type
    bool mainSequence = false;
};

// Main-sequence absolute V magnitude at a given temperature (Pecaut & Mamajek 2013, abridged).
float mainSequenceAbsMag(float teffK);

StarClassification classifyStar(const std::string& spectralType, float teffK, float absMag);

// Everything the panel shows about the selected star.
struct StarDetailsInput {
    uint32_t index = 0;
    const data::StarRecord* record = nullptr;
    const data::StarPhysics* physics = nullptr;  // may be null
    const data::StarInfo* info = nullptr;        // may be null
    const data::SimbadInfo* simbad = nullptr;    // may be null (no enrichment, or not in SIMBAD)
    DVec3 eye;                                   // camera position, parsecs
};

// Detail panel with an HR diagram of the catalogue, the selected star marked.
class StarDetailsPanel {
public:
    explicit StarDetailsPanel(const data::StarCatalog& catalog);

    // Screen area the panel covers (for keeping labels clear of it).
    ScreenRect region(const TextRenderer& text, const View& view, const StarDetailsInput& in) const;
    void draw(TextRenderer& text, const View& view, const StarDetailsInput& in) const;

    // Code points the panel's fixed text uses.
    static std::vector<uint32_t> codepoints();

private:
    ScreenRect layout(TextRenderer* out, const TextRenderer& text, const View& view, const StarDetailsInput& in) const;

    struct HrPoint {
        float u, v;  // 0..1 across the plot (u: hot -> cool, v: bright -> faint)
        Rgba8 color;
    };
    std::vector<HrPoint> hrPoints_;
};

// Full name of an IAU constellation abbreviation ("CMa" -> "Canis Major"); the input if unknown.
std::string constellationName(const std::string& abbreviation);

// Display name: proper name, else designation, else HIP/HD number, else "Star #index".
std::string starDisplayName(const data::StarInfo* info, uint32_t index);

}  // namespace sc
