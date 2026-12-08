#pragma once

#include <memory>
#include <vector>

#include "ShaderShared.h"
#include "rhi/RHI.h"

namespace sc {

// The glow around every bright thing on screen: a lens-like point spread function applied to the
// whole HDR image. A chain of half-resolution levels is built with a 13-tap downsample; level i
// is the image blurred over ~2^i pixels. They are recombined upward with a tent filter, each
// coarser level added in scaled by `falloff`, so the result is sum_i falloff^i blur_i(image):
// a tight core with wings falling off as a power law (~r^-(2 - log2 falloff)), like a real
// lens's scatter, rather than a single Gaussian. The result (level 0, half the HDR resolution)
// is mixed into the image at tone-mapping time (StarRenderSettings::bloomStrength).
// Cost is a fixed ~1.3 full-screen passes, independent of the number of stars.
class Bloom {
public:
    explicit Bloom(rhi::Device& device);

    // disks: resolved stars to glare more strongly than they are drawn (may be null).
    void apply(rhi::CommandList& cmd, rhi::Texture* hdr, const BloomDisks* disks = nullptr);
    rhi::Texture* result() const { return levels_.empty() ? nullptr : levels_.front().get(); }

    int maxLevels = 7;
    float radius = 1.0f;  // upsample filter radius in source texels
    float maxLuminance = 0.0f;  // >0: per-tap clamp on the bloom input (HDR units); off, as star
                                // glow sizes now come from bloom
    float falloff = 0.5f;       // weight of each coarser level relative to the finer one
    float threshold = 0.0f;     // HDR luminance below which nothing glows
    float pixelScale = 2.0f;    // pixels per point (Linux: level 0's size follows it, see ensureLevels)

private:
    void ensureLevels(uint32_t width, uint32_t height);

    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> down_, up_;
    std::vector<std::unique_ptr<rhi::Texture>> levels_;
    uint32_t width_ = 0, height_ = 0;
    uint32_t divisor_ = 0;  // level 0 = the HDR size / this
};

}  // namespace sc
