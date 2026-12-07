#include "app/NebulaDetails.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <utility>

#include "app/PanelFormat.h"
#include "render/StarRenderer.h"

namespace sc {

using namespace panel;

namespace {

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

// "05h 35m 17s"
std::string formatRa(double deg) {
    const double h = std::fmod(deg / 15.0 + 24.0, 24.0);
    int hh = int(h), mm = int((h - hh) * 60), ss = int(std::lround(((h - hh) * 60 - mm) * 60));
    if (ss == 60) ss = 0, ++mm;
    if (mm == 60) mm = 0, hh = (hh + 1) % 24;
    char b[32];
    std::snprintf(b, sizeof b, "%02dh %02dm %02ds", hh, mm, ss);
    return b;
}

// "−5° 23′"
std::string formatDec(double deg) {
    const double a = std::abs(deg);
    int d = int(a), m = int(std::lround((a - d) * 60));
    if (m == 60) m = 0, ++d;
    char b[32];
    std::snprintf(b, sizeof b, "%d° %02d′", d, m);
    return (deg < 0 ? "−" : "+") + std::string(b);
}

// An angle in arcminutes as ′ or ″.
std::string formatAngle(double arcmin) {
    return arcmin >= 1.0 ? fmt(arcmin < 10 ? "%.1f′" : "%.0f′", arcmin) : fmt("%.0f″", arcmin * 60);
}

std::string formatLy(double pc) {
    const double ly = pc * 3.261563777;
    return ly < 10 ? fmt("%.1f ly", ly) : fmt("%.0f ly", ly);
}

}  // namespace

std::vector<uint32_t> NebulaDetailsPanel::codepoints() {
    std::set<uint32_t> cps;
    const std::string s = "·×°′″−±–";
    for (size_t i = 0; i < s.size();) cps.insert(nextCodepoint(s, i));
    return {cps.begin(), cps.end()};
}

ScreenRect NebulaDetailsPanel::region(const TextRenderer& text, const View& view, const data::Nebula& n) const {
    return layout(nullptr, text, view, n);
}

void NebulaDetailsPanel::draw(TextRenderer& text, const View& view, const data::Nebula& n) const {
    ScreenRect r = layout(nullptr, text, view, n);
    text.addRect(r.x0, r.y0, r.x1, r.y1, kPanel);
    text.addRect(r.x1 - 3 * view.pixelScale, r.y0, r.x1, r.y1, kHeading);  // accent bar
    layout(&text, text, view, n);
}

ScreenRect NebulaDetailsPanel::layout(TextRenderer* out, const TextRenderer& text, const View& view,
                                      const data::Nebula& n) const {
    const FontAtlas& f = text.font();
    const float s = view.pixelScale;
    const float line = std::round(f.lineHeight * 1.25f);
    const float pad = 16 * s;
    const float w = 390 * s;
    const float x0 = float(view.width) - 24 * s - w, y0 = 24 * s;
    const float xl = x0 + pad, xr = x0 + w - pad;
    float y = y0 + pad + f.ascent;
    auto put = [&](const std::string& str, float x, Rgba8 c) {
        if (out) out->addText(str, x, y, c, false);
    };
    auto rule = [&](float baseline) {
        float ry = baseline + f.descent + 3 * s;
        if (out) out->addRect(xl, ry, xr, ry + std::max(1.0f, s), kRule);
    };

    put(n.name, xl, kHeading);
    y += line;
    std::string kind = n.kind.empty() ? "Nebula" : n.kind;
    kind[0] = char(std::toupper(static_cast<unsigned char>(kind[0])));
    if (!n.aliases.empty()) {
        std::string a = n.aliases;
        for (size_t p; (p = a.find(',')) != std::string::npos;) a.replace(p, 1, "  ·  ");
        kind += "  ·  " + a;
    }
    for (const auto& l : wrapItems(text, kind, xr - xl)) {
        put(l, xl, kKind);
        y += line;
    }
    rule(y - line);
    y += line * 0.6f;

    std::vector<std::pair<std::string, std::string>> rows;
    rows.push_back({"Position", "RA " + formatRa(n.raDeg) + "  ·  Dec " + formatDec(n.decDeg)});
    rows.push_back({"Distance", formatDistance(n.distPc)});
    if (!n.distRef.empty()) rows.push_back({"From", n.distRef});
    const double wPc = 2.0 * length(n.halfRight), hPc = 2.0 * length(n.halfUp);
    rows.push_back({n.texture.empty() ? "Extent" : "Image field", formatAngle(n.widthArcmin) + " × " + formatAngle(n.heightArcmin) + "  ·  " +
                                       formatLy(wPc) + " × " + formatLy(hPc)});
    if (n.texelArcsec > 0) rows.push_back({"Resolution", fmt("%.2g″ per pixel", n.texelArcsec)});
    if (n.vmag > 0) rows.push_back({"Brightness", fmt(n.galaxy ? "V %.1f (whole galaxy)" : "V %.1f (whole nebula)", n.vmag)});
    if (!n.credit.empty()) rows.push_back({"Image", n.credit + (n.licence.empty() ? "" : "  ·  " + n.licence)});

    float keyW = 0;
    for (const auto& r : rows) keyW = std::max(keyW, text.measure(r.first));
    const float xv = xl + keyW + 14 * s;
    for (const auto& r : rows) {
        put(r.first, xl, kKey);
        for (const auto& l : wrapItems(text, r.second, xr - xv)) {
            put(l, xv, kValue);
            y += line;
        }
    }
    y += line * 0.3f;
    rule(y - line);
    y += line * 0.6f;
    for (const auto& l : wrap(text, n.description, xr - xl)) {
        put(l, xl, kBody);
        y += line;
    }
    return {x0, y0, x0 + w, y - f.ascent + pad};
}

ScreenRect drawScope(TextRenderer* out, const TextRenderer& text, const View& view, double magnification,
                     const data::Nebulae& nebulae, bool nebulaeShown) {
    const float s = view.pixelScale;
    const float cx = 0.5f * float(view.width), cy = 0.5f * float(view.height);
    // A thin field stop: the eyepiece's edge, well inside the window.
    if (out) strokeArc(*out, cx, cy, 0.47f * float(view.height), 0.0f, 2.0f * float(kPi), std::max(1.0f, s), Rgba8{120, 145, 190, 70});

    const double fieldArcmin = double(view.fovY) * (180.0 / kPi) * 60.0;
    const double fieldW = 2.0 * std::atan(std::tan(0.5 * double(view.fovY)) * double(view.width) / double(view.height)) *
                          (180.0 / kPi) * 60.0;
    std::string readout = "SCOPE  " + fmt(magnification < 10 ? "%.1f×" : "%.0f×", magnification) + "   ·   field " +
                          formatAngle(fieldW) + " × " + formatAngle(fieldArcmin);
    // A nebula image under the centre of the view: past its resolution, say so.
    std::string warn;
    if (nebulaeShown) {
        const double pixelArcsec = double(view.fovY) / double(view.height) * 206264.8 * double(view.pixelScale);
        for (const data::Nebula& n : nebulae.all()) {
            double u, v;
            if (n.texelArcsec <= 0 || StarRenderer::nebulaFade(n, view.eye) < 0.3f) continue;
            if (!n.cardUv(view.eye, view.forward, u, v) || data::Nebula::windowRadius(u, v) > 0.9) continue;
            if (pixelArcsec < 0.7 * double(n.texelArcsec))
                warn = "Beyond the " + n.name + " image's resolution (" + fmt("%.2g″", n.texelArcsec) + " per pixel)";
        }
    }
    const FontAtlas& f = text.font();
    const float line = std::round(f.lineHeight * 1.25f);
    const float y = 28.0f * s + f.ascent;
    const float w = std::max(text.measure(readout), text.measure(warn));
    if (out) {
        out->addText(readout, cx - 0.5f * text.measure(readout), y, Rgba8{150, 175, 215, 230});
        if (!warn.empty()) out->addText(warn, cx - 0.5f * text.measure(warn), y + line, Rgba8{255, 186, 110, 230});
    }
    return {cx - 0.5f * w - 6 * s, y - f.ascent - 4 * s, cx + 0.5f * w + 6 * s, y + (warn.empty() ? 0 : line) + 6 * s};
}

ScreenRect drawHeld(TextRenderer* out, const TextRenderer& text, const View& view, const data::Nebula& n) {
    const float s = view.pixelScale;
    const FontAtlas& f = text.font();
    const float line = std::round(f.lineHeight * 1.25f);
    const float cx = 0.5f * float(view.width), y = 28.0f * s + f.ascent;
    const double fromEarth = length(view.eye);  // the Sun stands in for Earth
    const std::string a = "On Earth's line of sight to the " + n.name + "  ·  " + formatLy(fromEarth) + " from Earth";
    const std::string b = "Scroll or W / S: closer, farther   ·   Esc: free the camera";
    if (out) {
        out->addText(a, cx - 0.5f * text.measure(a), y, Rgba8{150, 175, 215, 230});
        out->addText(b, cx - 0.5f * text.measure(b), y + line, Rgba8{120, 140, 180, 200});
    }
    const float w = std::max(text.measure(a), text.measure(b));
    return {cx - 0.5f * w - 6 * s, y - f.ascent - 4 * s, cx + 0.5f * w + 6 * s, y + line + 6 * s};
}

}  // namespace sc
