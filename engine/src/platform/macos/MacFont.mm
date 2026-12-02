// Glyph atlas rasterisation with CoreText.

#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <cmath>
#include <set>

#include "platform/Platform.h"

namespace sc::platform {

FontAtlas rasterizeFont(const std::string& family, float pixelSize, const std::vector<uint32_t>& codepoints) {
    CTFontRef font = nullptr;
    if (!family.empty()) {
        CFStringRef name = CFStringCreateWithCString(nullptr, family.c_str(), kCFStringEncodingUTF8);
        font = CTFontCreateWithName(name, pixelSize, nullptr);
        CFRelease(name);
    }
    if (!font) font = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, pixelSize, nullptr);

    FontAtlas atlas;
    atlas.pixelSize = pixelSize;
    atlas.ascent = (float)CTFontGetAscent(font);
    atlas.descent = (float)CTFontGetDescent(font);
    atlas.lineHeight = atlas.ascent + atlas.descent + (float)CTFontGetLeading(font);

    std::set<uint32_t> wanted(codepoints.begin(), codepoints.end());
    for (uint32_t c = 32; c < 127; ++c) wanted.insert(c);

    struct Item {
        uint32_t cp;
        CGGlyph glyph;
        int bx, by, w, h;  // integer ink box (CG y-up) with 1px margin
        double advance;
    };
    std::vector<Item> items;
    for (uint32_t cp : wanted) {
        UniChar chars[2];
        CFIndex n = 1;
        if (cp > 0xFFFF) {
            uint32_t v = cp - 0x10000;
            chars[0] = UniChar(0xD800 + (v >> 10));
            chars[1] = UniChar(0xDC00 + (v & 0x3FF));
            n = 2;
        } else {
            chars[0] = UniChar(cp);
        }
        CGGlyph glyphs[2] = {0, 0};
        if (!CTFontGetGlyphsForCharacters(font, chars, glyphs, n) || glyphs[0] == 0) continue;
        CGRect r = CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationDefault, glyphs, nullptr, 1);
        CGSize adv;
        CTFontGetAdvancesForGlyphs(font, kCTFontOrientationDefault, glyphs, &adv, 1);
        int bx = (int)std::floor(r.origin.x), by = (int)std::floor(r.origin.y);
        int w = (int)std::ceil(r.origin.x + r.size.width) - bx + 2;
        int h = (int)std::ceil(r.origin.y + r.size.height) - by + 2;
        if (r.size.width <= 0 || r.size.height <= 0) w = h = 0;  // whitespace
        items.push_back({cp, glyphs[0], bx, by, w, h, adv.width});
    }

    // Shelf packing, tallest first.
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
    atlas.height = (uint32_t)H;
    atlas.pixels.assign(size_t(W) * H, 0);

    CGColorSpaceRef gray = CGColorSpaceCreateDeviceGray();
    CGContextRef ctx = CGBitmapContextCreate(atlas.pixels.data(), W, H, 8, W, gray, kCGImageAlphaNone);
    CGContextSetGrayFillColor(ctx, 1.0, 1.0);
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetShouldSmoothFonts(ctx, false);
    CGContextSetShouldSubpixelPositionFonts(ctx, false);
    CGContextSetShouldSubpixelQuantizeFonts(ctx, false);

    for (size_t i = 0; i < items.size(); ++i) {
        const Item& it = items[i];
        Glyph g;
        g.advance = (float)it.advance;
        if (it.w > 0) {
            auto [gx, gy] = pos[i];
            // Bitmap row 0 is the top; CG coordinates are y-up from the bottom.
            CGPoint origin = CGPointMake(gx + 1 - it.bx, (H - gy - it.h) + 1 - it.by);
            CTFontDrawGlyphs(font, &it.glyph, &origin, 1, ctx);
            g.x = (uint16_t)gx;
            g.y = (uint16_t)gy;
            g.w = (uint16_t)it.w;
            g.h = (uint16_t)it.h;
            g.bearingX = (int16_t)(it.bx - 1);
            g.bearingY = (int16_t)(it.by + it.h - 1);
        }
        atlas.glyphs[it.cp] = g;
    }

    CGContextRelease(ctx);
    CGColorSpaceRelease(gray);
    CFRelease(font);
    return atlas;
}

}  // namespace sc::platform
