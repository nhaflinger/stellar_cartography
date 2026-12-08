#include "render/Bloom.h"

#include <algorithm>
#include <cmath>

#include "ShaderShared.h"

namespace sc {

Bloom::Bloom(rhi::Device& device) : device_(device) {
    down_ = device_.createRenderPipeline({.vertexEntry = "fullscreenVertex",
                                          .fragmentEntry = "bloomDownsample",
                                          .colorFormat = rhi::PixelFormat::RGBA16Float,
                                          .blend = rhi::BlendMode::Opaque,
                                          .topology = rhi::PrimitiveTopology::Triangle,
                                          .debugName = "bloom downsample"});
    up_ = device_.createRenderPipeline({.vertexEntry = "fullscreenVertex",
                                        .fragmentEntry = "bloomUpsample",
                                        .colorFormat = rhi::PixelFormat::RGBA16Float,
                                        .blend = rhi::BlendMode::Additive,
                                        .topology = rhi::PrimitiveTopology::Triangle,
                                        .debugName = "bloom upsample"});
}

void Bloom::ensureLevels(uint32_t width, uint32_t height) {
#if defined(__linux__)
    // The blur works in pixels, and the look was tuned on a Retina Mac (2 pixels per point), where
    // level 0 at half resolution is one texel per point. On a 1x display that would make every
    // glow twice as wide on screen, so level 0 is kept at one texel per point here too.
    const uint32_t divisor = std::clamp(uint32_t(std::lround(pixelScale)), 1u, 2u);
#else
    const uint32_t divisor = 2;
#endif
    if (width == width_ && height == height_ && divisor == divisor_ && !levels_.empty()) return;
    width_ = width;
    height_ = height;
    divisor_ = divisor;
    levels_.clear();
    uint32_t w = std::max(1u, width / divisor), h = std::max(1u, height / divisor);
    for (int i = 0; i < maxLevels && w >= 8 && h >= 8; ++i) {
        levels_.push_back(device_.createTexture({.width = w,
                                                 .height = h,
                                                 .format = rhi::PixelFormat::RGBA16Float,
                                                 .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::ShaderRead,
                                                 .debugName = "bloom level " + std::to_string(i)}));
        w /= 2;
        h /= 2;
    }
}

void Bloom::apply(rhi::CommandList& cmd, rhi::Texture* hdr, const BloomDisks* disks) {
    const BloomDisks none{};
    ensureLevels(hdr->width(), hdr->height());
    if (levels_.empty()) return;

    auto pass = [&](rhi::RenderPipeline* pipe, rhi::Texture* src, rhi::Texture* dst, rhi::LoadOp load) {
        BloomUniforms u{1.0f / float(src->width()), 1.0f / float(src->height()), float(dst->width()),
                        float(dst->height()), radius, src == hdr ? maxLuminance : 0.0f, falloff,
                        src == hdr ? threshold : 0.0f};
        cmd.beginRenderPass({.colorTarget = dst, .load = load, .label = "bloom"});
        cmd.setPipeline(pipe);
        cmd.setTexture(rhi::ShaderStage::Fragment, 0, src);
        cmd.setBytes(rhi::ShaderStage::Fragment, 0, &u, sizeof u);
        if (src == hdr) cmd.setBytes(rhi::ShaderStage::Fragment, 1, disks ? disks : &none, sizeof(BloomDisks));
        cmd.draw(rhi::PrimitiveTopology::Triangle, 3);
        cmd.endRenderPass();
    };

    rhi::Texture* src = hdr;
    for (auto& level : levels_) {
        pass(down_.get(), src, level.get(), rhi::LoadOp::DontCare);
        src = level.get();
    }
    for (size_t i = levels_.size() - 1; i > 0; --i)
        pass(up_.get(), levels_[i].get(), levels_[i - 1].get(), rhi::LoadOp::Load);
}

}  // namespace sc
