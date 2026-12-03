#pragma once

// The sights of the reticle approach (OrbitCamera::approach), drawn as circular telescopic sights.
// Stage 1: a wide ring closes on the region around the destination (its system), then grows with
// it as the camera dives in until it passes off screen. Stage 2: a telescopic sight (ring, heavy
// posts, fine hairlines, a clear gap round the star) closes on the star and holds while the camera
// dives in. Each lock-on: hairlines run in from the screen edges, the ring contracts while four
// arcs spin round it and settle, the sight flashes twice, and a readout types in beside it.

#include <string>

#include "render/Camera.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

struct ReticleInput {
    OrbitCamera::ReticleDisplay state;
    std::string name;            // the star
    std::string regionName;      // stage 1, e.g. "Sirius system"
    std::string regionDetail;    // stage 1, e.g. "6 stars  ·  2 planets" (may be empty)
    double distancePc = 0;       // camera to star now
    double startDistancePc = 0;  // when the approach began (for the magnification)
    float diskPixels = 0;        // the star's drawn radius
};

// Draws onto out, or with out == nullptr only measures. Returns the screen area star labels
// should keep clear of (the readout, and the stage-2 sight), {0,0,0,0} when nothing is shown.
ScreenRect drawReticle(TextRenderer* out, const TextRenderer& text, const View& view, const ReticleInput& in);

}  // namespace sc
