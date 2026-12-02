#pragma once

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sc {

// A glyph's cell in the atlas and its placement relative to the pen position on the baseline.
// Screen space is y-down: the cell's top-left goes at (penX + bearingX, baseline - bearingY).
struct Glyph {
    uint16_t x = 0, y = 0, w = 0, h = 0;  // atlas cell, pixels
    int16_t bearingX = 0;                 // cell left, relative to pen
    int16_t bearingY = 0;                 // cell top above baseline (positive = up)
    float advance = 0;                    // pen advance, pixels
};

// Single-channel (coverage) glyph atlas rasterised at one pixel size.
struct FontAtlas {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> pixels;  // width * height, row 0 = top
    float pixelSize = 0, ascent = 0, descent = 0, lineHeight = 0;
    std::unordered_map<uint32_t, Glyph> glyphs;

    const Glyph* find(uint32_t codepoint) const {
        auto it = glyphs.find(codepoint);
        return it == glyphs.end() ? nullptr : &it->second;
    }
};

// Decode the next UTF-8 code point from s at i (advances i). Invalid bytes yield U+FFFD.
inline uint32_t nextCodepoint(std::string_view s, size_t& i) {
    auto byte = [&](size_t k) { return static_cast<uint8_t>(s[k]); };
    uint8_t c = byte(i++);
    if (c < 0x80) return c;
    int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : -1;
    if (extra < 0 || i + extra > s.size()) return 0xFFFD;
    uint32_t cp = c & (0x3F >> extra);
    for (int k = 0; k < extra; ++k) {
        uint8_t cc = byte(i);
        if ((cc & 0xC0) != 0x80) return 0xFFFD;
        cp = (cp << 6) | (cc & 0x3F);
        ++i;
    }
    return cp;
}

}  // namespace sc
