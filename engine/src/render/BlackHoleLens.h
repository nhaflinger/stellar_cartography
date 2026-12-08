#pragma once

// A black hole's gravitational lensing and its accretion flow (shaders/metal/Lens.metal): a
// full-screen pass from the finished HDR scene to a second target, run only while a black hole
// bends the view by more than a twentieth of a pixel somewhere; pixels the hole barely bends are
// copied. One hole at a time: the one whose lensing is largest on screen.

#include <memory>

#include "ShaderShared.h"
#include "core/Math.h"
#include "render/View.h"
#include "rhi/RHI.h"

namespace sc {

struct LensTarget {
    DVec3 position;        // parsecs
    double rsPc = 0;       // Schwarzschild radius, parsecs
    DVec3 discNormal{0, 0, 1};
    float discKind = SC_LENS_DISC_NONE;
    float discInnerRs = 3, discOuterRs = 0;
    float discTemp = 0, discRadiance = 0;
};

struct BlackHoleLensSettings {
    float marchImpact = 30.0f;   // Schwarzschild radii: closer rays are traced
    float stepAngle = 0.02f;     // radians per step
    float maxSteps = 400.0f;
    float minPixels = 0.05f;     // the pass runs while the largest bend on screen exceeds this
};

class BlackHoleLens {
public:
    explicit BlackHoleLens(rhi::Device& device);

    // Whether target bends the view noticeably (its Einstein ring, or its disc, in view).
    static bool visible(const LensTarget& target, const View& view, float minPixels);

    // Lenses scene into its own target and returns it (same size and format as scene).
    rhi::Texture* apply(rhi::CommandList& cmd, rhi::Texture* scene, const View& view, const LensTarget& target,
                        const SkyUniforms& sky, rhi::Texture* dome);

    BlackHoleLensSettings settings;

private:
    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> pipeline_;
    std::unique_ptr<rhi::Texture> out_, lut_, black_;
    static constexpr float kLutMinLog = 3.0f, kLutMaxLog = 8.0f;  // 1,000 K .. 100 million K
};

}  // namespace sc
