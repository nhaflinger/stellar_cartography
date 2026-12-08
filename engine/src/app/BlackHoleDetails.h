#pragma once

// Detail panel (top right) for a selected black hole: what kind, its mass and size, how it was
// found, its companion and orbit, and how far the camera is from it in its own units.

#include <cstdint>
#include <vector>

#include "core/Math.h"
#include "data/BlackHoles.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

class BlackHoleDetailsPanel {
public:
    // cameraPc: the camera's distance from the hole (parsecs).
    ScreenRect region(const TextRenderer& text, const View& view, const data::BlackHole& h, double cameraPc) const;
    void draw(TextRenderer& text, const View& view, const data::BlackHole& h, double cameraPc) const;

private:
    ScreenRect layout(TextRenderer* out, const TextRenderer& text, const View& view, const data::BlackHole& h,
                      double cameraPc) const;
};

}  // namespace sc
