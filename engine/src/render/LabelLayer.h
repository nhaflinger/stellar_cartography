#pragma once

#include <functional>
#include <unordered_map>
#include <vector>

#include "data/Labels.h"
#include "data/StarCatalog.h"
#include "render/LabelMode.h"
#include "render/StarRenderer.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

// Chooses which star labels to show each frame and queues them on a TextRenderer.
// Candidates are ranked by apparent brightness from the camera (proper names favoured) and
// placed greedily, skipping any label that would overlap one already placed. Labels already on
// screen are strongly favoured (hysteresis) and labels fade in and out, so a moving camera does not
// make neighbouring labels swap places every frame.
class LabelLayer {
public:
    LabelLayer(const data::StarCatalog& catalog, std::vector<data::StarLabel> labels);

    void layout(const View& view, const StarRenderSettings& stars, float magReferenceOffset, TextRenderer& text);

    // Every code point the labels use, for building the font atlas.
    std::vector<uint32_t> codepoints() const;
    size_t labelCount() const { return labels_.size(); }
    // Star record indices labelled in the last layout() call, and each label's opacity (0..1).
    const std::vector<uint32_t>& placedStars() const { return placed_; }
    const std::vector<float>& placedOpacity() const { return placedOpacity_; }
    // The screen rectangles of the labels drawn in the last layout() call (others avoid them).
    const std::vector<ScreenRect>& drawnRects() const { return drawn_; }

    LabelMode mode = LabelMode::Names;
    int maxLabels = 45;
    float minFlux = 0.12f;  // labels appear once a star is this bright on screen
    std::vector<ScreenRect> blocked;  // screen areas labels must avoid (HUD panels)
    const class ResolvedStars* resolved = nullptr;  // to place labels beside resolved disks
    const class PlanetRenderer* planets = nullptr;  // likewise for planets and moons drawn as disks
    // Solar System bodies: placed at their full-precision positions (a float record can be tens
    // of km out, more than a small moon's size, so its label would jump about as it moves).
    const class SolarBodies* bodies = nullptr;
    // Other moving records (from movingFirst on, e.g. black holes and their companions): their
    // full-precision positions, if set.
    uint32_t movingFirst = UINT32_MAX;
    std::function<DVec3(uint32_t)> movingPosition;
    double frameSeconds = 1.0 / 60.0;                // set each frame: drives the fades
    double fadeSeconds = 0.3;

private:
    struct Candidate {
        const data::StarLabel* label;
        const std::string* text;
        float sx, sy, flux, priority, starRadius;
    };

    const data::StarCatalog& catalog_;
    std::vector<data::StarLabel> labels_;
    std::vector<Candidate> scratch_;
    std::vector<uint32_t> placed_;
    std::vector<float> placedOpacity_;
    std::vector<ScreenRect> drawn_;
    std::unordered_map<uint32_t, float> opacity_;  // labels on screen or fading out
};

}  // namespace sc
