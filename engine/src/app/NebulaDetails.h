#pragma once

// Detail panel (top right) for a selected nebula: what it is, where, how far and how large, and
// its image's credit. Nebulae are image cards, examined with the scope rather than travelled to.

#include <cstdint>
#include <vector>

#include "data/Nebulae.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

class NebulaDetailsPanel {
public:
    ScreenRect region(const TextRenderer& text, const View& view, const data::Nebula& n) const;
    void draw(TextRenderer& text, const View& view, const data::Nebula& n) const;
    static std::vector<uint32_t> codepoints();

private:
    ScreenRect layout(TextRenderer* out, const TextRenderer& text, const View& view, const data::Nebula& n) const;
};

// The scope's eyepiece: a thin field stop, and a readout of the magnification and the field. Past
// the resolution of a nebula image under the centre of the view, says so. Returns the readout's
// rectangle (labels keep clear of it).
ScreenRect drawScope(TextRenderer* out, const TextRenderer& text, const View& view, double magnification,
                     const data::Nebulae& nebulae, bool nebulaeShown);

// While the view is held on a nebula's line of sight from Earth: says so, and how far from Earth
// along it the camera is. Returns the readout's rectangle.
ScreenRect drawHeld(TextRenderer* out, const TextRenderer& text, const View& view, const data::Nebula& n);

}  // namespace sc
