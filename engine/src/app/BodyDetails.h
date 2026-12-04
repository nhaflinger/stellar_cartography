#pragma once

// Detail panel (top right) for a selected Solar System body: what it is, its size and mass, its
// orbit and rotation, and where it is today.

#include <cstdint>
#include <vector>

#include "app/SolarBodies.h"
#include "render/TextRenderer.h"
#include "render/View.h"

namespace sc {

struct BodyDetailsInput {
    uint32_t record = 0;
    const SolarBodies* bodies = nullptr;
    DVec3 eye;  // camera position, parsecs
};

class BodyDetailsPanel {
public:
    ScreenRect region(const TextRenderer& text, const View& view, const BodyDetailsInput& in) const;
    void draw(TextRenderer& text, const View& view, const BodyDetailsInput& in) const;
    static std::vector<uint32_t> codepoints();

private:
    ScreenRect layout(TextRenderer* out, const TextRenderer& text, const View& view, const BodyDetailsInput& in) const;
};

}  // namespace sc
