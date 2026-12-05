#pragma once

#include <array>
#include <functional>
#include <memory>

#include "data/SkyDome.h"
#include "data/StarCatalog.h"
#include "render/Bloom.h"
#include "render/ResolvedStars.h"
#include "render/View.h"
#include "rhi/RHI.h"

namespace sc {

struct StarRenderSettings {
    float magReference = 6.5f;  // apparent magnitude drawn at unit flux (naked-eye limit)
    float exposure = 1.0f;      // star flux multiplier
    float saturation = 1.8f;    // 1 = physical blackbody hue; >1 exaggerates
    float pointSizeMin = 2.5f;  // points (scaled by pixelScale)
    float pointSizeMax = 40.0f; // points
    float fluxCutoff = 1.5e-3f;
    float displayExposure = 1.0f;  // tone-mapping exposure

    bool bloom = true;
    // The glow (Bloom.h) is the only thing that makes a bright star look bigger than a faint one;
    // stars themselves are all the same small point. Keep it subtle: no spikes, no flares.
    float bloomStrength = 0.6f;    // how much of the (thresholded) blurred light is added back
    float bloomFalloff = 0.4f;     // glow wings: weight of each coarser bloom level
    float bloomThreshold = 2.0f;   // only light brighter than this glows (no haze from faint stars)

    // The sky dome: the glow of the stars fainter than the catalogue, at the stars' own photometry
    // (so the exposure and auto-gain apply to it alike).
    bool skyDome = true;
    float skyStrength = 1.0f;      // 1 = physical
    float skyRadiusPc = 4000.0f;   // seen as a sphere this size around the Sun: parallax on long trips
};

// Draws a star catalog into an HDR target with additive point sprites, then tone-maps to output.
class StarRenderer {
public:
    StarRenderer(rhi::Device& device, rhi::PixelFormat outputFormat);

    // Records from movingFirst on (Solar System bodies, exoplanets) move: updateMoving() uploads
    // them each frame. The rest are uploaded once.
    void setCatalog(const data::StarCatalog& catalog, uint32_t movingFirst = UINT32_MAX);
    // Uploads the moving records relative to the eye, at full-precision positions (record index ->
    // parsecs): a float record is far too coarse for a planet beside a star tens of parsecs away.
    // render() must then be given a view from the same eye.
    void updateMoving(const data::StarCatalog& catalog, const DVec3& eye, const std::function<DVec3(uint32_t)>& position);
    uint32_t starCount() const { return fixedCount_; }
    // The sky dome's map (data::SkyDome); without one, none is drawn.
    void setSkyDome(const data::SkyDome& dome);
    bool hasSkyDome() const { return skyTex_ != nullptr; }

    // magReferenceOffset is added to settings.magReference (used for zoom-dependent auto gain).
    // resolved: stars currently drawn as disks (may be null). timeSeconds animates surfaces.
    void render(rhi::CommandList& cmd, const View& view, rhi::Texture* output, float magReferenceOffset = 0.0f,
                const ResolvedStars* resolved = nullptr, float timeSeconds = 0.0f);

    StarRenderSettings settings;
    // Solar System bodies, drawn over the stars in the same pass (may be null).
    const class PlanetRenderer* planets = nullptr;

private:
    void ensureHdrTarget(uint32_t width, uint32_t height);

    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> starPipeline_;
    std::unique_ptr<rhi::RenderPipeline> tonemapPipeline_;
    std::unique_ptr<rhi::RenderPipeline> surfacePipeline_;
    std::unique_ptr<rhi::RenderPipeline> skyPipeline_;
    std::unique_ptr<rhi::Texture> skyTex_;
    float skyMagZero_ = 20.0f;
    std::array<std::unique_ptr<rhi::Buffer>, 3> surfaceRing_;
    std::unique_ptr<rhi::Texture> granulation_;  // 3D, tileable: convection cells for star surfaces
    size_t surfaceRingIndex_ = 0;
    Bloom bloom_;
    std::unique_ptr<rhi::Buffer> stars_;
    std::array<std::unique_ptr<rhi::Buffer>, 3> movingRing_;  // per frame in flight
    size_t movingRingIndex_ = 0;
    rhi::Buffer* moving_ = nullptr;  // this frame's
    uint32_t fixedCount_ = 0, movingCount_ = 0;
    std::unique_ptr<rhi::Texture> hdr_;
    std::unique_ptr<rhi::Texture> depth_;  // for body meshes; made when first needed
};

}  // namespace sc
