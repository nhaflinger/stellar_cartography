#include "render/LabelLayer.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "app/SolarBodies.h"
#include "render/Photometry.h"
#include "render/PlanetRenderer.h"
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
    placedOpacity_.clear();
    drawn_.clear();
    if (mode == LabelMode::Off || view.width == 0 || view.height == 0) {
        opacity_.clear();
        return;
    }
    const float step = float(frameSeconds / fadeSeconds);

    const float W = float(view.width), H = float(view.height);
    const float magRef = stars.magReference + magReferenceOffset;
    const float sizeMin = stars.pointSizeMin * view.pixelScale, sizeMax = stars.pointSizeMax * view.pixelScale;

    // The Sun's place on screen: a planet is named however faint, once it is clear of it.
    const DVec3 sunRel = DVec3{} - view.eye;
    const Vec4 sunClip = view.viewProj * Vec4{float(sunRel.x), float(sunRel.y), float(sunRel.z), 1.0f};
    const bool sunAhead = sunClip.w > 0;
    const float sunX = sunAhead ? (sunClip.x / sunClip.w * 0.5f + 0.5f) * W : 0.0f;
    const float sunY = sunAhead ? (0.5f - sunClip.y / sunClip.w * 0.5f) * H : 0.0f;
    const float clearOfSun = 40.0f * view.pixelScale;

    scratch_.clear();
    for (const auto& l : labels_) {
        const std::string* str = !l.name.empty() ? &l.name : nullptr;
        if (!str && mode == LabelMode::All && !l.designation.empty()) str = &l.designation;
        if (!str) continue;

        const auto& s = catalog_.stars[l.index];
        const DVec3 pos = bodies && bodies->isBody(l.index) ? bodies->positionPc(l.index)
                          : movingPosition && l.index >= movingFirst ? movingPosition(l.index)
                                                                     : DVec3(double(s.x), double(s.y), double(s.z));
        DVec3 rel = pos - view.eye;
        float dist = float(length(rel));
        float flux = starFlux(s.absMag, dist, magRef, stars.exposure);
        // A body drawn as a disk has handed its point's light over to the disk: label it as bright.
        if (planets && planets->diskPixels(l.index) > 0) flux = std::max(flux, 10.0f);
        auto shown = opacity_.find(l.index);
        const bool wasShown = shown != opacity_.end() && shown->second > 0;
        const bool hole = s.flags & data::StarFlag::BlackHole;
        if (hole) flux = minFlux;  // dark: named wherever it is in view, as faint as the threshold
        const bool planet = bodies && bodies->isBody(l.index) && !bodies->isExoplanet(l.index) &&
                            bodies->body(l.index).kind == "planet";
        if (flux < minFlux * (wasShown ? 0.6f : 1.0f) && !planet) continue;  // hysteresis on the threshold too

        Vec4 clip = view.viewProj * Vec4{float(rel.x), float(rel.y), float(rel.z), 1.0f};
        if (clip.w <= 0) continue;
        float nx = clip.x / clip.w, ny = clip.y / clip.w;
        if (planet && flux < minFlux) {
            // One of the eight planets, too faint to be named by brightness: named anyway where it
            // stands clear of the Sun (from afar they all sit on it), as bright as the threshold.
            const float px = (nx * 0.5f + 0.5f) * W, py = (0.5f - ny * 0.5f) * H;
            if (sunAhead && std::hypot(px - sunX, py - sunY) < clearOfSun) continue;
            flux = minFlux;
        }
        if (nx < -1.02f || nx > 1.02f || ny < -1.02f || ny > 1.02f) continue;
        if (resolved && resolved->occludes(rel, l.index)) continue;  // behind a resolved star
        if (planets && planets->occludes(rel, l.index)) continue;    // or a planet

        // Favour proper names, and stars near the centre of view (where the user is looking and
        // the orbit target sits), so the focus of attention is always named.
        float r2 = nx * nx * (W / H) * (W / H) + ny * ny;
        float centreBoost = 1.0f + 50.0f * std::exp(-r2 / (2.0f * 0.05f * 0.05f));
        float priority = flux * (l.name.empty() ? 1.0f : 4.0f) * centreBoost * (wasShown ? 4.0f : 1.0f);
        if (planet) priority = std::max(priority, 1e6f);  // the planets are named before any star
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
    struct Fading {
        const Candidate* c;
        ScreenRect r;
        float x, baseline;
    };
    std::vector<Fading> fading;  // candidates that lost their slot but are still fading out
    std::unordered_map<uint32_t, float> next;
    auto draw = [&](const Candidate& c, float x, float baseline, float opacity) {
        Rgba8 col = c.label->name.empty() ? kDesignationColor : kNameColor;
        float a = std::clamp(0.45f + 0.3f * std::log10(c.flux / minFlux), 0.45f, 1.0f) * opacity;
        col.a = uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f);
        text.addText(*c.text, x, baseline, col);
        placed_.push_back(c.label->index);
        placedOpacity_.push_back(opacity);
    };
    for (const Candidate& c : scratch_) {
        auto it = opacity_.find(c.label->index);
        const float prev = it != opacity_.end() ? it->second : 0.0f;
        float w = text.measure(*c.text);
        // Glow radius grows with brightness; keep the label just outside the visible core.
        float disk = std::max(resolved ? resolved->diskPixels(c.label->index) : 0.0f,
                              planets ? planets->diskPixels(c.label->index) : 0.0f);
        float x = c.sx + std::max({c.starRadius * 0.6f, 2.0f * view.pixelScale, disk}) + gap;
        float baseline = c.sy + (font.ascent - font.descent) * 0.5f;
        ScreenRect r{x - pad, baseline - font.ascent - pad, x + w + pad, baseline + font.descent + pad};
        bool fits = int(placed.size()) < maxLabels && r.x1 <= W && r.y0 >= 0 && r.y1 <= H &&
                    std::none_of(placed.begin(), placed.end(), [&](const ScreenRect& p) { return p.overlaps(r); });
        if (!fits) {
            if (prev > 0) fading.push_back({&c, r, x, baseline});
            continue;
        }
        placed.push_back(r);
        float opacity = std::min(1.0f, prev + step);
        next[c.label->index] = opacity;
        if (std::any_of(blocked.begin(), blocked.end(), [&](const ScreenRect& b) { return b.overlaps(r); })) continue;
        draw(c, x, baseline, opacity);
        drawn_.push_back(r);
    }
    // Labels that lost their slot fade out where they are, unless a placed label now covers them.
    for (const Fading& f : fading) {
        float opacity = opacity_[f.c->label->index] - step;
        if (opacity <= 0) continue;
        if (std::any_of(placed.begin(), placed.end(), [&](const ScreenRect& p) { return p.overlaps(f.r); })) continue;
        next[f.c->label->index] = opacity;
        if (std::any_of(blocked.begin(), blocked.end(), [&](const ScreenRect& b) { return b.overlaps(f.r); })) continue;
        draw(*f.c, f.x, f.baseline, opacity);
        drawn_.push_back(f.r);
    }
    opacity_ = std::move(next);
}

}  // namespace sc
