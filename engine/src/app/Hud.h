#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"
#include "platform/Platform.h"
#include "render/LabelMode.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

// Everything the on-screen status readout reports.
struct HudState {
    bool showStatus = true;
    LabelMode labels = LabelMode::Names;
    bool grid = true;
    bool dropLines = true;
    bool autoGain = true;
    bool bloom = true;
    int gaia = -1;     // -1 none, 0 off, 1 on, 2 tinted
    int skyDome = -1;  // -1 none, 0 off, 1 as the eye sees it, 2 photographic
    int nebulae = -1;  // nebula cards: 1 on, 0 off, -1 not in the build  // the Milky Way's glow: 1 on, 0 off, -1 not in the build
    float exposure = 1.0f;
    float exposureBoost = 1.0f;  // > 1: exposing for a nebula
    float saturation = 1.0f;
    uint64_t starCount = 0;    // every star shown: the catalogue's, Gaia's G < 12 and the star tree's
    uint64_t starsDrawn = 0;   // of them, drawn as points this frame (0: all of them)
    float fps = 0.0f;
    float refreshHz = 0.0f;  // display refresh, the frame-rate cap with vsync (0 = uncapped/unknown)
    double zoomDistancePc = 0.0;  // camera distance from the orbit target
    DVec3 target;                 // orbit target, parsecs
    double speedPcPerSec = 0.0;   // fly-to speed; shown while > 0
    bool reticleTravel = true;    // travel style: reticle approach, or the plotted route
    double recordingSeconds = -1.0;  // >= 0 while a movie records (its length so far)
    bool recordingOverlays = false;  // the movie takes the panels and status too
    std::string notice;              // a brief note (a file saved), shown at noticeOpacity
    float noticeOpacity = 0.0f;
};

// Non-ASCII characters the HUD draws (the speed readout's scientific notation).
std::vector<uint32_t> hudCodepoints();

// The single list of controls: printed to the terminal and shown in the help window.
void printControls();
std::vector<platform::HelpSection> helpSections();

// Screen areas the HUD will cover this frame (for keeping star labels clear of it).
std::vector<ScreenRect> hudRegions(const TextRenderer& text, const View& view, const HudState& state);

// Queues the status bar and speed readout onto text.
void drawHud(TextRenderer& text, const View& view, const HudState& state);

// Queues the REC light and time, and the brief note below it (never in a movie: drawn last).
void drawRecordingIndicator(TextRenderer& text, const View& view, const HudState& state);

}  // namespace sc
