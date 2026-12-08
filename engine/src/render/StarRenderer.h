#pragma once

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "data/Nebulae.h"
#include "data/SkyDome.h"
#include "data/StarCatalog.h"
#include "render/BlackHoleLens.h"
#include "render/Bloom.h"
#include "render/ResolvedStars.h"
#include "render/StarTreeStream.h"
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
    // An exposure for the nebulae alone: the cards and the hydrogen glow, not the stars (the app
    // raises it while the view is held on a nebula, stretching it as its photograph was).
    float exposureBoost = 1.0f;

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
    // The hydrogen glow (emission nebulae) within the dome: at its physical 1 it is invisible (the
    // eye barely sees H-alpha); 10 shows it faintly, more like a long exposure.
    float emissionStrength = 10.0f;
    // The Milky Way's look: as the eye sees it (physical brightness), or as a long-exposure
    // photograph does: brighter, with a contrast stretch. The gain brightens every star point too
    // (the catalogue's and Gaia's); the stretch is the glow's only.
    bool skyPhoto = true;
    float skyPhotoGain = 6.0f;
    float skyPhotoContrast = 1.6f;
    float skyPhotoRef = 1.0f;       // texel value left unchanged by the stretch (~20 mag/arcsec^2: bright star clouds)
    float skySaturation = 1.0f;    // the dome's colour: its real colour (the stars' saturation exaggerates theirs)
    // Nebula cards: drawn at the dome's photometry. At 1 (physical) the bright ones (the Orion
    // Nebula's core is ~18 mag/arcsec^2) show well; the dome's faint hydrogen glow needs its 10.
    bool nebulae = true;
    float nebulaStrength = 1.0f;
    // How much of the glow behind a nebula's bright parts it hides (not physical; for contrast).
    float nebulaOcclusion = 0.85f;
    float skyRadiusPc = 4000.0f;   // seen as a sphere this size around the Sun (at least 3x the eye's distance): parallax on long trips
    // Gaia's stars that the catalogue lacks, as points (setFieldStars): with the dome holding only
    // the light of the stars fainter than them, the Milky Way is made of them.
    bool fieldStars = true;
    bool fieldTint = false;        // draw them in a flat green, to tell them from the catalogue's
    // The star tree (setStarTree): Gaia DR4's fainter stars, streamed. Its stars bright enough to see
    // are points; the rest are a glow that replaces the dome's starlight away from the Sun.
    bool starTree = true;
    // A tree star is a point once its flux reaches this (else it is part of the glow): the glow is
    // where the Milky Way's dust lanes show, and a field of countless barely visible points hides them.
    float treeStarFlux = 0.04f;
    // Near the Sun the dome is the faint stars' glow (exact from here, at 0.2 deg); the tree's glow
    // takes over as the eye leaves, between these distances from the Sun (parsecs).
    float treeGlowFrom = 200.0f, treeGlowTo = 800.0f;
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
    // The nebulae's image cards (textures from buildDir/textures/); kept by pointer: `nebulae` must
    // outlive the renderer's use of it.
    void setNebulae(const data::Nebulae& nebulae, const std::string& buildDir);
    bool hasNebulae() const { return !cards_.empty(); }
    // Gaia's stars as points (gaia_stars.scst): drawn like the catalogue's, but not part of it
    // (never picked, labelled or suppressed). Uploaded once.
    void setFieldStars(const data::StarCatalog& field);
    uint32_t fieldStarCount() const { return fieldCount_; }
    // The star tree (data::StarTree, kept by reference: it must outlive the renderer's use of it).
    void setStarTree(const data::StarTree& tree);
    bool hasStarTree() const { return tree_ != nullptr; }
    StarTreeStream* starTree() { return tree_.get(); }
    // Loads the nodes a view wants before the first frame (startup, screenshots).
    void warmUpStarTree(const View& view) { if (tree_) tree_->warmUp(view); }
    // How much of a nebula's card shows from `eye`: 1 near Earth's line of sight, fading out as the
    // view turns more than ~25 degrees away from it (the image is only right from near Earth).
    static float nebulaFade(const data::Nebula& n, const DVec3& eye);
    // The light (HDR, before the display exposure) of a nebula image's brightest texel, as last
    // drawn; 0 before the first frame.
    float nebulaPeakLight(const data::Nebula& n) const { return lastSurfaceScale_ * n.exposePeak * settings.nebulaStrength; }

    // magReferenceOffset (the zoom-dependent auto gain) is added to settings.magReference for the
    // catalogue's star points, not Gaia's G < 12 points; the dome and nebula cards keep settings.magReference.
    // resolved: stars currently drawn as disks (may be null). timeSeconds animates surfaces.
    // How much of the sky's starlight comes from the star tree's glow rather than the dome: 0 near
    // the Sun, rising to 1 between settings.treeGlowFrom and treeGlowTo (0 without the tree).
    float treeGlowWeightAt(const View& view) const;
    void render(rhi::CommandList& cmd, const View& view, rhi::Texture* output, float magReferenceOffset = 0.0f,
                const ResolvedStars* resolved = nullptr, float timeSeconds = 0.0f);

    StarRenderSettings settings;
    // Solar System bodies, drawn over the stars in the same pass (may be null).
    const class PlanetRenderer* planets = nullptr;
    // The black hole whose lensing (and disc) to draw this frame, or null (it must outlive render()).
    void setLensTarget(const LensTarget* target) { lensTarget_ = target; }
    BlackHoleLensSettings& lensSettings() { return lens_->settings; }

private:
    void ensureHdrTarget(uint32_t width, uint32_t height);

    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> starPipeline_;
    std::unique_ptr<rhi::RenderPipeline> tonemapPipeline_;
    std::unique_ptr<rhi::RenderPipeline> surfacePipeline_;
    std::unique_ptr<rhi::RenderPipeline> skyPipeline_;
    std::unique_ptr<rhi::RenderPipeline> fieldGlowPipeline_;  // Gaia's faint G < 12 stars into the tree's glow
    std::unique_ptr<rhi::Texture> skyTex_;
    float skyMagZero_ = 20.0f;
    float skyEmission_[3] = {1, 0, 0};
    std::unique_ptr<rhi::RenderPipeline> nebulaPipeline_;
    struct Card {
        const data::Nebula* nebula;
        std::unique_ptr<rhi::Texture> texture;
    };
    std::vector<Card> cards_;
    float lastSurfaceScale_ = 0;
    std::array<std::unique_ptr<rhi::Buffer>, 3> surfaceRing_;
    std::unique_ptr<rhi::Texture> granulation_;  // 3D, tileable: convection cells for star surfaces
    size_t surfaceRingIndex_ = 0;
    Bloom bloom_;
    std::unique_ptr<BlackHoleLens> lens_;
    const LensTarget* lensTarget_ = nullptr;
    std::unique_ptr<rhi::Buffer> stars_;
    std::array<std::unique_ptr<rhi::Buffer>, 3> movingRing_;  // per frame in flight
    size_t movingRingIndex_ = 0;
    rhi::Buffer* moving_ = nullptr;  // this frame's
    uint32_t fixedCount_ = 0, movingCount_ = 0;
    std::unique_ptr<StarTreeStream> tree_;
    std::unique_ptr<rhi::Texture> glow_;        // the star tree's unopened subtrees' light, 1/8 size
    std::unique_ptr<rhi::Texture> glowPoints_;  // its opened nodes' faint points, half size, mipmapped
    std::unique_ptr<rhi::Texture> blackTex_;  // bound when there is no dome or glow
    std::unique_ptr<rhi::Buffer> field_;
    uint32_t fieldCount_ = 0;
    std::unique_ptr<rhi::Texture> hdr_;
    std::unique_ptr<rhi::Texture> depth_;  // for body meshes; made when first needed
};

}  // namespace sc
