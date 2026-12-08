// Glyph atlas rasterisation with FreeType, the font found by fontconfig (MacFont.mm on macOS).

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

#include "platform/Platform.h"

namespace sc::platform {

namespace {

// The file and face index fontconfig picks for a family ("" = the desktop's sans-serif UI font).
std::pair<std::string, int> findFont(const std::string& family) {
    FcInit();
    FcPattern* pattern = FcNameParse(reinterpret_cast<const FcChar8*>(family.empty() ? "sans-serif" : family.c_str()));
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result;
    FcPattern* match = FcFontMatch(nullptr, pattern, &result);
    FcPatternDestroy(pattern);
    std::pair<std::string, int> out{"", 0};
    if (match) {
        FcChar8* file = nullptr;
        if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch) out.first = reinterpret_cast<const char*>(file);
        FcPatternGetInteger(match, FC_INDEX, 0, &out.second);
        FcPatternDestroy(match);
    }
    return out;
}

}  // namespace

FontAtlas rasterizeFont(const std::string& family, float pixelSize, const std::vector<uint32_t>& codepoints) {
    auto [file, index] = findFont(family);
    if (file.empty()) throw std::runtime_error("no font found for '" + family + "'");
    FT_Library lib;
    if (FT_Init_FreeType(&lib)) throw std::runtime_error("FreeType failed to start");
    FT_Face face;
    if (FT_New_Face(lib, file.c_str(), index, &face)) {
        FT_Done_FreeType(lib);
        throw std::runtime_error("cannot open font " + file);
    }
    FT_Set_Char_Size(face, 0, FT_F26Dot6(std::lround(pixelSize * 64.0f)), 72, 72);  // 1 pt = 1 px

    FontAtlas atlas;
    atlas.pixelSize = pixelSize;
    atlas.ascent = float(face->size->metrics.ascender) / 64.0f;
    atlas.descent = -float(face->size->metrics.descender) / 64.0f;
    atlas.lineHeight = float(face->size->metrics.height) / 64.0f;

    std::set<uint32_t> wanted(codepoints.begin(), codepoints.end());
    for (uint32_t c = 32; c < 127; ++c) wanted.insert(c);

    struct Item {
        uint32_t cp;
        int left, top, w, h;  // ink box (bitmap_left, bitmap_top) and cell size with a 1 px margin
        float advance;
        std::vector<uint8_t> coverage;
        int pitchW;           // the coverage's width (cell width - 2)
    };
    std::vector<Item> items;
    for (uint32_t cp : wanted) {
        if (FT_Get_Char_Index(face, cp) == 0) continue;  // missing: skipped, as on macOS
        // Light hinting (vertical only) keeps CoreText's unhinted shapes while staying crisp.
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT)) continue;
        const FT_GlyphSlot g = face->glyph;
        const FT_Bitmap& bm = g->bitmap;
        Item it{cp, g->bitmap_left, g->bitmap_top, 0, 0, float(g->advance.x) / 64.0f, {}, int(bm.width)};
        if (bm.width > 0 && bm.rows > 0 && bm.pixel_mode == FT_PIXEL_MODE_GRAY) {
            it.w = int(bm.width) + 2;
            it.h = int(bm.rows) + 2;
            it.coverage.resize(size_t(bm.width) * bm.rows);
            for (unsigned y = 0; y < bm.rows; ++y)
                std::copy_n(bm.buffer + int(y) * bm.pitch, bm.width, it.coverage.begin() + y * bm.width);
        }
        items.push_back(std::move(it));
    }

    // Shelf packing, tallest first (as MacFont.mm).
    std::vector<size_t> order(items.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return items[a].h > items[b].h; });
    const int W = 1024, pad = 1;
    std::vector<std::pair<int, int>> pos(items.size());
    int x = pad, y = pad, rowH = 0;
    for (size_t i : order) {
        const Item& it = items[i];
        if (it.w == 0) continue;
        if (x + it.w + pad > W) {
            x = pad;
            y += rowH + pad;
            rowH = 0;
        }
        pos[i] = {x, y};
        x += it.w + pad;
        rowH = std::max(rowH, it.h);
    }
    int H = 16;
    while (H < y + rowH + pad) H *= 2;

    atlas.width = W;
    atlas.height = uint32_t(H);
    atlas.pixels.assign(size_t(W) * H, 0);
    for (size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        Glyph g;
        g.advance = it.advance;
        if (it.w > 0) {
            auto [gx, gy] = pos[i];
            for (int r = 0; r < it.h - 2; ++r)
                std::copy_n(it.coverage.begin() + size_t(r) * size_t(it.pitchW), it.pitchW,
                            atlas.pixels.begin() + size_t(gy + 1 + r) * W + size_t(gx + 1));
            g.x = uint16_t(gx);
            g.y = uint16_t(gy);
            g.w = uint16_t(it.w);
            g.h = uint16_t(it.h);
            g.bearingX = int16_t(it.left - 1);  // the cell's left, with its margin
            g.bearingY = int16_t(it.top + 1);   // the cell's top above the baseline
        }
        atlas.glyphs[it.cp] = g;
    }
    FT_Done_Face(face);
    FT_Done_FreeType(lib);
    return atlas;
}

}  // namespace sc::platform
