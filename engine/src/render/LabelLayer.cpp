#include "render/LabelLayer.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "render/Photometry.h"
#include "render/ResolvedStars.h"

namespace sc {

namespace {
const Rgba8 kNameColor{160, 198, 255, 255};
const Rgba8 kDesignationColor{118, 146, 196, 255};
}  // namespace

LabelLayer::LabelLayer(const data::StarCatalog& catalog, std::vector<data::StarLabel> labels)
    : catalog_(catalog), labels_(std::move(labels)) {
    std::erase_if(labels_, [&](const data::StarLabel& l) { return l.index >= catalog_.stars.size(); });
}

std::vector<uint32_t> LabelLayer::codepoints() const {
    std::set<uint32_t> cps;
    for (const auto& l : labels_)
        for (const std::string* s : {&l.name, &l.designation})
            for (size_t i = 0; i < s->size();) cps.insert(nextCodepoint(*s, i));
    return {cps.begin(), cps.end()};
}

void LabelLayer::layout(const View& view, const StarRenderSettings& stars, float magReferenceOffset,
                        TextRenderer& text) {
    placed_.clear();
    if (mode == LabelMode::Off || view.width == 0 || view.height == 0) return;

    const float W = float(view.width), H = float(view.height);
    const float magRef = stars.magReference + magReferenceOffset;
    const float sizeMin = stars.pointSizeMin * view.pixelScale, sizeMax = stars.pointSizeMax * view.pixelScale;

    scratch_.clear();
    for (const auto& l : labels_) {
        const std::string* str = !l.name.empty() ? &l.name : nullptr;
        if (!str && mode == LabelMode::All && !l.designation.empty()) str = &l.designation;
        if (!str) continue;

        const auto& s = catalog_.stars[l.index];
        DVec3 rel = DVec3(double(s.x), double(s.y), double(s.z)) - view.eye;
        float dist = float(length(rel));
        float flux = starFlux(s.absMag, dist, magRef, stars.exposure);
        if (flux < minFlux) continue;

        Vec4 clip = view.viewProj * Vec4{float(rel.x), float(rel.y), float(rel.z), 1.0f};
        if (clip.w <= 0) continue;
        float nx = clip.x / clip.w, ny = clip.y / clip.w;
        if (nx < -1.02f || nx > 1.02f || ny < -1.02f || ny > 1.02f) continue;
        if (resolved && resolved->occludes(rel, l.index)) continue;  // behind a resolved star

        // Favour proper names, and stars near the centre of view (where the user is looking and
        // the orbit target sits), so the focus of attention is always named.
        float r2 = nx * nx * (W / H) * (W / H) + ny * ny;
        float centreBoost = 1.0f + 50.0f * std::exp(-r2 / (2.0f * 0.05f * 0.05f));
        float priority = flux * (l.name.empty() ? 1.0f : 4.0f) * centreBoost;
        scratch_.push_back({&l, str, (nx * 0.5f + 0.5f) * W, (0.5f - ny * 0.5f) * H, flux, priority,
                            0.5f * starPointSize(flux, sizeMin, sizeMax)});
    }
    std::sort(scratch_.begin(), scratch_.end(),
              [](const Candidate& a, const Candidate& b) { return a.priority > b.priority; });

    const FontAtlas& font = text.font();
    const float gap = 3.0f * view.pixelScale;
    const float pad = 2.0f * view.pixelScale;
    // Layout ignores HUD panels, so toggling a panel never changes labels elsewhere;
    // labels a panel covers keep their slot but are simply not drawn.
    std::vector<ScreenRect> placed;
    for (const Candidate& c : scratch_) {
        if (int(placed.size()) >= maxLabels) break;
        float w = text.measure(*c.text);
        // Glow radius grows with brightness; keep the label just outside the visible core.
        float disk = resolved ? resolved->diskPixels(c.label->index) : 0.0f;
        float x = c.sx + std::max({c.starRadius * 0.6f, 2.0f * view.pixelScale, disk}) + gap;
        float baseline = c.sy + (font.ascent - font.descent) * 0.5f;
        ScreenRect r{x - pad, baseline - font.ascent - pad, x + w + pad, baseline + font.descent + pad};
        if (r.x1 > W || r.y0 < 0 || r.y1 > H) continue;
        if (std::any_of(placed.begin(), placed.end(), [&](const ScreenRect& p) { return p.overlaps(r); })) continue;
        placed.push_back(r);
        if (std::any_of(blocked.begin(), blocked.end(), [&](const ScreenRect& b) { return b.overlaps(r); })) continue;
        placed_.push_back(c.label->index);

        Rgba8 col = c.label->name.empty() ? kDesignationColor : kNameColor;
        float a = std::clamp(0.45f + 0.3f * std::log10(c.flux / minFlux), 0.45f, 1.0f);
        col.a = uint8_t(a * 255.0f);
        text.addText(*c.text, x, baseline, col);
    }
}

}  // namespace sc
