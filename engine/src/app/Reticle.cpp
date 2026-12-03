#include "app/Reticle.h"

#include <algorithm>
#include <cmath>

#include "app/PanelFormat.h"

namespace sc {

namespace {

constexpr float kTau = 6.2831853f;

float ramp(float a, float b, float x) { return std::clamp((x - a) / (b - a), 0.0f, 1.0f); }
float easeOut(float x) { return 1.0f - (1.0f - x) * (1.0f - x) * (1.0f - x); }

Rgba8 withAlpha(Rgba8 c, float a) {
    c.a = uint8_t(std::clamp(float(c.a) * a, 0.0f, 255.0f));
    return c;
}

// The first n code points of a UTF-8 string, and how many it has.
std::string firstCodepoints(const std::string& s, size_t n) {
    size_t i = 0, count = 0;
    while (i < s.size() && count < n) {
        ++i;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        ++count;
    }
    return s.substr(0, i);
}
size_t codepointCount(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) n += (c & 0xC0) != 0x80;
    return n;
}

std::string formatMagnification(double m) {
    if (m < 10) {
        char b[16];
        std::snprintf(b, sizeof b, "%.1f", m);
        return b;
    }
    double p = std::pow(10.0, std::max(0.0, std::floor(std::log10(m)) - 2));  // 3 significant figures
    return withCommas(std::llround(std::round(m / p) * p));
}

}  // namespace

ScreenRect drawReticle(TextRenderer* out, const TextRenderer& text, const View& view, const ReticleInput& in) {
    const auto& st = in.state;
    if (st.opacity <= 0 || st.lock <= 0) return {};
    ScreenPoint p = projectToScreen(view, st.star, 0.05f);
    if (!p.visible) return {};
    const float s = view.pixelScale;
    const float W = float(view.width), H = float(view.height);
    const bool region = st.stage == 1;
    const Rgba8 kAmber{255, 172, 84, 235};
    const Rgba8 kLine{255, 172, 84, 70};

    // Lock-on timeline (st.lock 0..1): edge hairlines run in (0-0.45), the ring contracts from
    // 3x and the arcs spin and settle (0-0.6), two flashes (0.62-0.86), readout types (0.5-0.85).
    const float a = st.lock;
    const float close = easeOut(ramp(0.0f, 0.6f, a));
    const float flash = a > 0.62f && a < 0.86f ? (std::fmod((a - 0.62f) / 0.12f, 1.0f) < 0.5f ? 0.25f : 1.0f) : 1.0f;
    // The sight fades as its dive ends: the region ring as it grows past the screen, the star
    // sight as the star arrives.
    const float fade = st.opacity * (1.0f - ramp(region ? 0.78f : 0.82f, 1.0f, st.dive));
    if (fade <= 0) return {};

    // Ring radius. Region: the region's projected size, at least 56 pt. Star: 46 pt, or clear of
    // the star's disk.
    float R;
    if (region) {
        const float pxPerRad = 0.5f * H / std::tan(0.5f * view.fovY);
        R = std::max(56.0f * s, float(st.regionRadius / std::max(in.distancePc, 1e-30)) * pxPerRad);
    } else {
        R = std::max(46.0f * s, in.diskPixels * 1.35f + 10.0f * s);
    }
    R *= 1.0f + 2.0f * (1.0f - close);
    const float alpha = fade * close * flash;
    const float t1 = std::max(1.0f, 1.0f * s), t15 = std::max(1.0f, 1.5f * s), t25 = std::max(2.0f, 2.5f * s);

    // Readout geometry (needed for the screen region even when only measuring).
    const float typed = ramp(0.5f, 0.85f, a);
    const FontAtlas& f = text.font();
    const float lineH = std::round(f.lineHeight * 1.15f);
    std::vector<std::pair<std::string, Rgba8>> lines;
    lines.push_back({region ? in.regionName : in.name, kAmber});
    if (region && !in.regionDetail.empty()) lines.push_back({in.regionDetail, panel::kBody});
    lines.push_back({"RANGE  " + formatDistance(in.distancePc), panel::kKey});
    if (st.dive > 0 && in.distancePc > 0 && in.startDistancePc > 0)
        lines.push_back({"MAG  ×" + formatMagnification(in.startDistancePc / in.distancePc), panel::kKey});
    float tw = 0;
    for (const auto& l : lines) tw = std::max(tw, text.measure(l.first));
    const float th = lineH * float(lines.size() - 1) + f.ascent + f.descent;
    // Beside the ring's upper-right (45 degrees), kept on screen.
    const float diag = R * 0.7071f;
    float tx = p.x + diag + 14.0f * s;
    if (tx + tw > W - 16.0f * s) tx = p.x - diag - 14.0f * s - tw;
    tx = std::clamp(tx, 16.0f * s, std::max(16.0f * s, W - 16.0f * s - tw));
    float ty = std::clamp(p.y - diag - th * 0.5f + f.ascent, f.ascent + 16.0f * s, H - th - 16.0f * s);
    ScreenRect rect{};
    if (typed > 0) rect = {tx, ty - f.ascent, tx + tw, ty - f.ascent + th};
    if (!region) {  // the star sight itself: keep the star's own label out of it
        ScreenRect ring{p.x - R, p.y - R, p.x + R, p.y + R};
        rect = rect.x1 > rect.x0 ? ScreenRect{std::min(rect.x0, ring.x0), std::min(rect.y0, ring.y0),
                                              std::max(rect.x1, ring.x1), std::max(rect.y1, ring.y1)}
                                 : ring;
    }
    if (!out) return rect;

    // Hairlines from the ring out to the screen edges, drawn in from the edges.
    const float run = easeOut(ramp(0.0f, 0.45f, a));
    const Rgba8 edge = withAlpha(kLine, fade);
    const float gap = 6.0f * s;
    auto hline = [&](float xa, float xb) { if (xb > xa) out->addRect(xa, p.y - t1 * 0.5f, xb, p.y + t1 * 0.5f, edge); };
    auto vline = [&](float ya, float yb) { if (yb > ya) out->addRect(p.x - t1 * 0.5f, ya, p.x + t1 * 0.5f, yb, edge); };
    hline(0.0f, std::min(p.x - R - gap, (p.x - R - gap) * run));
    hline(std::max(p.x + R + gap, W - (W - p.x - R - gap) * run), W);
    vline(0.0f, std::min(p.y - R - gap, (p.y - R - gap) * run));
    vline(std::max(p.y + R + gap, H - (H - p.y - R - gap) * run), H);

    if (alpha > 0) {
        const Rgba8 thin = withAlpha(kAmber, alpha * 0.6f), heavy = withAlpha(kAmber, alpha);
        // The ring.
        fillAnnulus(*out, p.x, p.y, R - t15 * 0.5f, R + t15 * 0.5f, thin);
        // Four arcs just outside it, spinning in during the lock and settling on the diagonals.
        const float spin = (1.0f - close) * 1.4f * kTau;
        const float arcR = R + 5.0f * s, half = (region ? 22.0f : 16.0f) * kTau / 360.0f;
        for (int k = 0; k < 4; ++k) {
            float c = kTau * (0.125f + 0.25f * float(k)) + spin;
            strokeArc(*out, p.x, p.y, arcR, c - half, c + half, t25, heavy);
        }
        // Cardinal ticks across the ring.
        const float tick = (region ? 9.0f : 6.0f) * s;
        out->addRect(p.x - t15 * 0.5f, p.y - R - tick * 0.5f, p.x + t15 * 0.5f, p.y - R + tick, heavy);
        out->addRect(p.x - t15 * 0.5f, p.y + R - tick, p.x + t15 * 0.5f, p.y + R + tick * 0.5f, heavy);
        out->addRect(p.x - R - tick * 0.5f, p.y - t15 * 0.5f, p.x - R + tick, p.y + t15 * 0.5f, heavy);
        out->addRect(p.x + R - tick, p.y - t15 * 0.5f, p.x + R + tick * 0.5f, p.y + t15 * 0.5f, heavy);
        if (!region) {
            // Telescopic sight: heavy posts from the ring in to 55%, then fine hairlines to a clear
            // gap round the star, with a small dot-mark halfway along each.
            const float post = R * 0.55f;
            const float g = std::max(in.diskPixels * 1.15f + 4.0f * s, R * 0.28f);
            const Rgba8 hair = withAlpha(kAmber, alpha * 0.75f);
            out->addRect(p.x - t25 * 0.5f, p.y - R, p.x + t25 * 0.5f, p.y - post, heavy);
            out->addRect(p.x - t25 * 0.5f, p.y + post, p.x + t25 * 0.5f, p.y + R, heavy);
            out->addRect(p.x - R, p.y - t25 * 0.5f, p.x - post, p.y + t25 * 0.5f, heavy);
            out->addRect(p.x + post, p.y - t25 * 0.5f, p.x + R, p.y + t25 * 0.5f, heavy);
            if (post > g) {
                out->addRect(p.x - t1 * 0.5f, p.y - post, p.x + t1 * 0.5f, p.y - g, hair);
                out->addRect(p.x - t1 * 0.5f, p.y + g, p.x + t1 * 0.5f, p.y + post, hair);
                out->addRect(p.x - post, p.y - t1 * 0.5f, p.x - g, p.y + t1 * 0.5f, hair);
                out->addRect(p.x + g, p.y - t1 * 0.5f, p.x + post, p.y + t1 * 0.5f, hair);
                const float m = 0.5f * (post + g), d = t25 * 0.5f;
                for (auto [dx, dy] : {std::pair{0.0f, -m}, {0.0f, m}, {-m, 0.0f}, {m, 0.0f}})
                    out->addRect(p.x + dx - d, p.y + dy - d, p.x + dx + d, p.y + dy + d, hair);
            }
        }
    }

    if (typed <= 0) return rect;
    float y = ty;
    for (const auto& [str, color] : lines) {
        size_t n = size_t(std::ceil(float(codepointCount(str)) * typed));
        out->addText(firstCodepoints(str, n), tx, y, withAlpha(color, fade));
        y += lineH;
    }
    return rect;
}

}  // namespace sc
