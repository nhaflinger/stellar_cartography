#pragma once

#include <cstdint>
#include <vector>

#include "core/Math.h"
#include "render/LabelMode.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

// Everything the on-screen status readout reports.
struct HudState {
    bool showHelp = false;
    bool showStatus = true;
    LabelMode labels = LabelMode::Names;
    bool grid = true;
    bool dropLines = true;
    bool autoGain = true;
    bool bloom = true;
    float exposure = 1.0f;
    float saturation = 1.0f;
    uint32_t starCount = 0;
    float fps = 0.0f;
    double zoomDistancePc = 0.0;  // camera distance from the orbit target
    DVec3 target;                 // orbit target, parsecs
};

// The single list of controls: printed to the terminal and drawn in the help panel.
void printControls();

// Screen areas the HUD will cover this frame (for keeping star labels clear of it).
std::vector<ScreenRect> hudRegions(const TextRenderer& text, const View& view, const HudState& state);

// Queues the help panel (if enabled) and the status bar onto text.
void drawHud(TextRenderer& text, const View& view, const HudState& state);

}  // namespace sc
