#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "rhi/RHI.h"
#include "text/FontAtlas.h"

namespace sc {

struct Rgba8 {
    uint8_t r = 255, g = 255, b = 255, a = 255;  // sRGB-encoded colour, linear alpha
};

// Screen-space text: queue strings for a frame, then draw them in one pass over the output.
class TextRenderer {
public:
    TextRenderer(rhi::Device& device, rhi::PixelFormat outputFormat, FontAtlas atlas);

    const FontAtlas& font() const { return atlas_; }
    float measure(std::string_view utf8) const;  // advance width in pixels

    void begin(uint32_t viewportWidth, uint32_t viewportHeight);
    // x = left edge of the pen, baselineY = baseline; pixels, origin top-left.
    void addText(std::string_view utf8, float x, float baselineY, Rgba8 color, bool shadow = true);
    // Filled rectangle (panels, bars), drawn in queue order with the text.
    void addRect(float x0, float y0, float x1, float y1, Rgba8 color);
    // Draws what was queued since begin() onto target (alpha blended, keeps existing contents):
    // all of it, or the part from mark first to mark last (marks from mark()). Up to two flushes
    // a frame (a movie frame is taken between them).
    void flush(rhi::CommandList& cmd, rhi::Texture* target, size_t first = 0, size_t last = SIZE_MAX);
    size_t mark() const { return vertices_.size(); }  // where the next queued text starts

private:
    struct TextVertex {
        float x, y, u, v;
        Rgba8 color;
    };
    static_assert(sizeof(TextVertex) == 20, "must match Text.metal");

    void emitGlyphs(std::string_view utf8, float x, float baselineY, Rgba8 color);

    static constexpr size_t kRingSize = 6;  // frames in flight (3) times flushes a frame (2)
    rhi::Device& device_;
    FontAtlas atlas_;
    std::unique_ptr<rhi::Texture> atlasTexture_;
    std::unique_ptr<rhi::RenderPipeline> pipeline_;
    std::array<std::unique_ptr<rhi::Buffer>, kRingSize> ring_;
    size_t ringIndex_ = 0;
    std::vector<TextVertex> vertices_;
    uint32_t viewportWidth_ = 0, viewportHeight_ = 0;
    float solidU_ = 0, solidV_ = 0;  // atlas texel that is fully opaque, for rectangles
};

}  // namespace sc
