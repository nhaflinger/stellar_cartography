#include "render/TextRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "ShaderShared.h"

namespace sc {

TextRenderer::TextRenderer(rhi::Device& device, rhi::PixelFormat outputFormat, FontAtlas atlas)
    : device_(device), atlas_(std::move(atlas)) {
    // Append a small opaque block below the glyphs; rectangles sample its centre.
    const uint32_t extra = 4;
    atlas_.pixels.resize(size_t(atlas_.width) * (atlas_.height + extra), 0);
    for (uint32_t y = atlas_.height; y < atlas_.height + extra; ++y)
        for (uint32_t x = 0; x < extra; ++x) atlas_.pixels[size_t(y) * atlas_.width + x] = 255;
    solidU_ = extra * 0.5f;
    solidV_ = atlas_.height + extra * 0.5f;
    atlas_.height += extra;
    atlasTexture_ = device_.createTexture({.width = atlas_.width,
                                           .height = atlas_.height,
                                           .format = rhi::PixelFormat::R8Unorm,
                                           .usage = rhi::TextureUsage::ShaderRead,
                                           .debugName = "font atlas"});
    device_.uploadTexture(atlasTexture_.get(), atlas_.pixels.data(), atlas_.width);
    pipeline_ = device_.createRenderPipeline({.vertexEntry = "textVertex",
                                              .fragmentEntry = "textFragment",
                                              .colorFormat = outputFormat,
                                              .blend = rhi::BlendMode::Alpha,
                                              .topology = rhi::PrimitiveTopology::Triangle,
                                              .debugName = "text"});
}

float TextRenderer::measure(std::string_view s) const {
    float w = 0;
    for (size_t i = 0; i < s.size();)
        if (const Glyph* g = atlas_.find(nextCodepoint(s, i))) w += g->advance;
    return w;
}

void TextRenderer::begin(uint32_t width, uint32_t height) {
    viewportWidth_ = width;
    viewportHeight_ = height;
    vertices_.clear();
}

void TextRenderer::addText(std::string_view s, float x, float baselineY, Rgba8 color, bool shadow) {
    if (shadow) {
        float o = std::max(1.0f, std::round(atlas_.pixelSize / 14.0f));
        emitGlyphs(s, x + o, baselineY + o, {0, 0, 0, uint8_t(color.a * 0.75f)});
    }
    emitGlyphs(s, x, baselineY, color);
}

void TextRenderer::addRect(float x0, float y0, float x1, float y1, Rgba8 color) {
    x0 = std::round(x0), y0 = std::round(y0), x1 = std::round(x1), y1 = std::round(y1);
    TextVertex a{x0, y0, solidU_, solidV_, color}, b{x1, y0, solidU_, solidV_, color};
    TextVertex c{x0, y1, solidU_, solidV_, color}, d{x1, y1, solidU_, solidV_, color};
    vertices_.insert(vertices_.end(), {a, b, c, b, d, c});
}

void TextRenderer::emitGlyphs(std::string_view s, float x, float baselineY, Rgba8 color) {
    float pen = std::round(x);
    float base = std::round(baselineY);
    for (size_t i = 0; i < s.size();) {
        const Glyph* g = atlas_.find(nextCodepoint(s, i));
        if (!g) continue;
        if (g->w > 0) {
            float x0 = pen + g->bearingX, y0 = base - g->bearingY;
            float x1 = x0 + g->w, y1 = y0 + g->h;
            float u0 = g->x, v0 = g->y, u1 = g->x + g->w, v1 = g->y + g->h;
            TextVertex a{x0, y0, u0, v0, color}, b{x1, y0, u1, v0, color};
            TextVertex c{x0, y1, u0, v1, color}, d{x1, y1, u1, v1, color};
            vertices_.insert(vertices_.end(), {a, b, c, b, d, c});
        }
        pen += std::round(g->advance);
    }
}

void TextRenderer::flush(rhi::CommandList& cmd, rhi::Texture* target, size_t first, size_t last) {
    last = std::min(last, vertices_.size());
    if (first >= last) return;

    // Each ring slot is reused only after kRingSize frames, when the GPU is done with it
    // (Device::beginCommandList bounds frames in flight to the same number).
    auto& buf = ring_[ringIndex_];
    ringIndex_ = (ringIndex_ + 1) % kRingSize;
    size_t bytes = (last - first) * sizeof(TextVertex);
    if (!buf || buf->size() < bytes)
        buf = device_.createBuffer({.size = std::max<size_t>(bytes * 2, 64 * 1024),
                                    .memory = rhi::MemoryUsage::CpuToGpu,
                                    .debugName = "text vertices"});
    std::memcpy(buf->mapped(), vertices_.data() + first, bytes);

    TextUniforms u{float(viewportWidth_), float(viewportHeight_), float(atlas_.width), float(atlas_.height)};
    cmd.beginRenderPass({.colorTarget = target, .load = rhi::LoadOp::Load, .label = "text and panels"});
    cmd.setPipeline(pipeline_.get());
    cmd.setBuffer(rhi::ShaderStage::Vertex, kTextBufVertices, buf.get());
    cmd.setBytes(rhi::ShaderStage::Vertex, kTextBufUniforms, &u, sizeof u);
    cmd.setTexture(rhi::ShaderStage::Fragment, 0, atlasTexture_.get());
    cmd.draw(rhi::PrimitiveTopology::Triangle, uint32_t(last - first));
    cmd.endRenderPass();
}

}  // namespace sc
