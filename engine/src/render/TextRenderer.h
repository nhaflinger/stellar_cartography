#pragma once

#include <array>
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
    // Draws everything queued since begin() onto target (alpha blended, keeps existing contents).
    void flush(rhi::CommandList& cmd, rhi::Texture* target);

private:
    struct TextVertex {
        float x, y, u, v;
        Rgba8 color;
    };
    static_assert(sizeof(TextVertex) == 20, "must match Text.metal");

    void emitGlyphs(std::string_view utf8, float x, float baselineY, Rgba8 color);

    static constexpr size_t kRingSize = 3;  // matches frames in flight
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
