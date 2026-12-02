#pragma once

#include <memory>
#include <vector>

#include "rhi/RHI.h"

namespace sc {

// Physically-motivated bloom: a chain of half-resolution levels built with a 13-tap
// downsample, then recombined upward with a tent filter (additive). The result (level 0,
// half the HDR resolution) is mixed into the image at tone-mapping time.
class Bloom {
public:
    explicit Bloom(rhi::Device& device);

    void apply(rhi::CommandList& cmd, rhi::Texture* hdr);
    rhi::Texture* result() const { return levels_.empty() ? nullptr : levels_.front().get(); }

    int maxLevels = 7;
    float radius = 1.0f;  // upsample filter radius in source texels
    float maxLuminance = 40.0f;  // per-tap clamp on the bloom input (HDR units)

private:
    void ensureLevels(uint32_t width, uint32_t height);

    rhi::Device& device_;
    std::unique_ptr<rhi::RenderPipeline> down_, up_;
    std::vector<std::unique_ptr<rhi::Texture>> levels_;
    uint32_t width_ = 0, height_ = 0;
};

}  // namespace sc
