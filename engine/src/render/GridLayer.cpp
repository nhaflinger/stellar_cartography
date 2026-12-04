#include "render/GridLayer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace sc {

namespace {

constexpr double kLyPerPc = 3.261563777;

float smoothstep(float e0, float e1, float x) {
    float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Visibility of a ring of radius r at the current zoom scale.
float ringAlpha(double r, double scale) {
    float q = float(r / scale);
    return smoothstep(0.04f, 0.12f, q) * (1.0f - smoothstep(2.0f, 6.0f, q));
}

Rgba8 rgba(uint8_t r, uint8_t g, uint8_t b, float a) { return {r, g, b, uint8_t(std::clamp(a, 0.0f, 1.0f) * 255.0f)}; }

std::string formatDistance(double pc) {
    char buf[64];
    double ly = pc * kLyPerPc;
    auto num = [](double v) {
        char b[32];
        std::snprintf(b, sizeof b, v >= 100 ? "%.0f" : "%.3g", v);
        return std::string(b);
    };
    if (pc >= 1000) std::snprintf(buf, sizeof buf, "%g kpc · %s kly", pc / 1000.0, num(ly / 1000.0).c_str());
    else std::snprintf(buf, sizeof buf, "%g pc · %s ly", pc, num(ly).c_str());
    return buf;
}

const DVec3 kX{1, 0, 0}, kY{0, 1, 0};

}  // namespace

std::vector<uint32_t> GridLayer::codepoints() { return {0x00B0 /* ° */, 0x00B7 /* · */}; }

void GridLayer::draw(const View& view, double scale, const data::StarCatalog& catalog,
                     const std::vector<uint32_t>& labelledStars, const std::vector<float>& labelOpacity,
                     LineRenderer& lines, TextRenderer& text) const {
    if (!enabled) return;
    const DVec3 sun{0, 0, 0};

    // ---- distance rings ----------------------------------------------------------------------
    double minR = 0, maxR = 0;
    for (int e = -2; e <= 5; ++e) {
        for (double m : {1.0, 2.0, 5.0}) {
            double r = m * std::pow(10.0, e);
            float a = ringAlpha(r, scale);
            if (a < 0.02f) continue;
            bool major = (m == 1.0);
            if (minR == 0) minR = r;
            maxR = r;
            lines.addCircle(sun, r, kX, kY, rgba(80, 130, 210, a * (major ? 0.42f : 0.24f)), major ? 1.3f : 1.0f, 192);

            if (a > 0.35f && (major || m == 5.0)) {
                // Ring label at l = 120 degrees, just outside the ring.
                double l = 120.0 * kPi / 180.0;
                ScreenPoint p = projectToScreen(view, DVec3{std::cos(l), std::sin(l), 0} * r);
                if (p.visible)
                    text.addText(formatDistance(r), p.x + 4 * view.pixelScale, p.y - 4 * view.pixelScale,
                                 rgba(120, 160, 225, a * 0.85f));
            }
        }
    }
    if (maxR == 0) return;

    // ---- longitude spokes -------------------------------------------------------------------
    for (int deg = 0; deg < 360; deg += 30) {
        double l = deg * kPi / 180.0;
        DVec3 dir{std::cos(l), std::sin(l), 0};
        bool cardinal = deg % 90 == 0;
        lines.addLine(dir * minR, dir * maxR, rgba(80, 130, 210, cardinal ? 0.34f : 0.18f), cardinal ? 1.3f : 1.0f);

        ScreenPoint p = projectToScreen(view, dir * (maxR * 1.06));
        if (!p.visible) continue;
        std::string label = std::to_string(deg) + "°";
        if (deg == 0) label += "  Galactic Centre";
        if (deg == 90) label += "  Rotation";
        if (deg == 180) label += "  Anticentre";
        float w = text.measure(label);
        text.addText(label, p.x - w * 0.5f, p.y + text.font().ascent * 0.35f,
                     rgba(140, 180, 240, cardinal ? 0.9f : 0.6f));
    }

    // ---- Sun marker --------------------------------------------------------------------------
    // A small ring around the Sun, for finding it from afar: a fixed size on screen (~0.7 deg
    // radius), so its radius follows the camera's distance from the Sun. Faded in between 0.2 and
    // 1 pc out: closer, the Sun is bright enough to find and its glow would swallow the ring.
    const double sunDist = length(view.eye - sun);
    const float markerAlpha = smoothstep(0.2f, 1.0f, float(sunDist));
    if (markerAlpha > 0)
        lines.addCircle(sun, 0.012 * sunDist, kX, kY, rgba(255, 205, 120, 0.85f * markerAlpha), 1.5f, 48);

    // ---- drop lines from labelled stars to the plane -----------------------------------------
    if (!dropLines) return;
    for (size_t k = 0; k < labelledStars.size(); ++k) {
        const uint32_t idx = labelledStars[k];
        const auto& s = catalog.stars[idx];
        if (s.flags & (data::StarFlag::Sun | data::StarFlag::Body)) continue;
        DVec3 p{s.x, s.y, s.z};
        DVec3 foot{s.x, s.y, 0.0};
        if (std::abs(s.z) < scale * 1e-3) continue;
        // Fade drop lines for stars far outside the grid.
        float a = (1.0f - smoothstep(1.0f, 2.0f, float(length(foot) / maxR))) *
                  (k < labelOpacity.size() ? labelOpacity[k] : 1.0f);  // fade with the label
        if (a <= 0) continue;
        lines.addLine(p, foot, rgba(110, 155, 220, 0.22f * a), 1.0f);
        lines.addCircle(foot, scale * 0.004, kX, kY, rgba(110, 155, 220, 0.4f * a), 1.0f, 16);
    }
}

}  // namespace sc
