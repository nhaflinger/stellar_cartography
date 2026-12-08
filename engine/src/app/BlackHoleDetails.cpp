#include "app/BlackHoleDetails.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

#include "app/PanelFormat.h"

namespace sc {

using namespace panel;

namespace {

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string formatKm(double km) {
    if (km >= 1e6) return sig3(km / 1e6) + " million km";
    return withCommas((long long)std::llround(km)) + " km";
}

std::string formatMass(const data::BlackHole& h) {
    if (h.mass >= 1e5) return sig3(h.mass / 1e6) + " million × Sun";
    std::string s = sig3(h.mass) + " × Sun";
    if (std::isfinite(h.massLo) && std::isfinite(h.massHi))
        s += "  (" + sig3(h.massLo) + "–" + sig3(h.massHi) + ")";
    return s;
}

std::string formatPeriod(double d) {
    if (d < 1.0) return fmt("%.1f hours", d * 24.0);
    if (d < 400.0) return fmt(d < 10 ? "%.2f days" : "%.0f days", d);
    return fmt("%.1f years", d / 365.25);
}

const char* kindLabel(const data::BlackHole& h) {
    switch (h.kind) {
        case data::BlackHoleKind::Dormant: return "Dormant stellar black hole";
        case data::BlackHoleKind::XRay: return "Stellar black hole in an X-ray binary";
        case data::BlackHoleKind::Supermassive: return "Supermassive black hole";
    }
    return "Black hole";
}

std::string discLabel(const data::BlackHole& h) {
    switch (h.disc) {
        case data::Disc::None: return "None: nothing falls in, so it is dark (seen only by its bending of light)";
        case data::Disc::Quiet: return "A dim disc, in quiescence between outbursts";
        case data::Disc::Active: return "A bright disc, fed by its companion";
        case data::Disc::Faint: return "A faint, hot glow: it swallows very little";
    }
    return "";
}

}  // namespace

ScreenRect BlackHoleDetailsPanel::region(const TextRenderer& text, const View& view, const data::BlackHole& h,
                                         double cameraPc) const {
    return layout(nullptr, text, view, h, cameraPc);
}

void BlackHoleDetailsPanel::draw(TextRenderer& text, const View& view, const data::BlackHole& h, double cameraPc) const {
    ScreenRect r = layout(nullptr, text, view, h, cameraPc);
    text.addRect(r.x0, r.y0, r.x1, r.y1, kPanel);
    text.addRect(r.x1 - 3 * view.pixelScale, r.y0, r.x1, r.y1, kHeading);  // accent bar
    layout(&text, text, view, h, cameraPc);
}

ScreenRect BlackHoleDetailsPanel::layout(TextRenderer* out, const TextRenderer& text, const View& view,
                                         const data::BlackHole& h, double cameraPc) const {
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

    put(h.name, xl, kHeading);
    y += line;
    std::string kind = kindLabel(h);
    if (!h.aliases.empty() && h.aliases.rfind("Gaia DR4", 0) != 0) {
        std::string a = h.aliases;
        for (size_t p; (p = a.find(',')) != std::string::npos;) a.replace(p, 1, "  ·  ");
        kind += "  ·  " + a;
    }
    for (const auto& l : wrapItems(text, kind, xr - xl)) {
        put(l, xl, kKind);
        y += line;
    }
    rule(y - line);
    y += line * 0.6f;

    const double rsKm = h.schwarzschildKm();
    std::vector<std::pair<std::string, std::string>> rows;
    rows.push_back({"Mass", formatMass(h)});
    rows.push_back({"Event horizon", formatKm(rsKm) + " in radius (Schwarzschild)"});
    rows.push_back({"Distance", formatDistance(h.distPc) + " from the Sun"});
    rows.push_back({"Camera", formatDistance(cameraPc) + "  ·  " +
                              withCommas((long long)std::llround(cameraPc / h.schwarzschildPc())) + " horizon radii"});
    if (h.kind != data::BlackHoleKind::Supermassive) {
        std::string comp;
        if (std::isfinite(h.companionMass)) comp = sig3(h.companionMass) + " × Sun";
        if (!h.companionType.empty()) comp += (comp.empty() ? "" : "  ·  ") + h.companionType;
        if (!h.gaiaDr4.empty()) comp += (comp.empty() ? "" : "  ·  ") + std::string("Gaia DR4 ") + h.gaiaDr4;
        if (!comp.empty()) rows.push_back({"Companion", comp});
        std::string orbit;
        if (std::isfinite(h.periodD)) orbit = formatPeriod(h.periodD);
        if (std::isfinite(h.aAu)) orbit += "  ·  " + sig3(h.aAu) + " AU apart";
        if (h.kind == data::BlackHoleKind::Dormant && h.ecc > 0) orbit += "  ·  e " + fmt("%.2f", h.ecc);
        if (std::isfinite(h.inclDeg)) orbit += "  ·  tilted " + fmt("%.0f°", h.inclDeg);
        if (!orbit.empty()) rows.push_back({"Orbit", orbit});
    }
    rows.push_back({"Accretion", discLabel(h)});
    rows.push_back({"Found by", h.ref});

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
    std::string body = h.notes;
    if (h.kind == data::BlackHoleKind::Dormant)
        body = "Found by the wobble of its companion star in Gaia's measurements: a dark body of " + sig3(h.mass) +
               " solar masses, too heavy for anything but a black hole." + (body.empty() ? "" : " " + body);
    if (!body.empty()) {
        y += line * 0.3f;
        rule(y - line);
        y += line * 0.6f;
        for (const auto& l : wrap(text, body, xr - xl)) {
            put(l, xl, kBody);
            y += line;
        }
    }
    return {x0, y0, x0 + w, y - f.ascent + pad};
}

}  // namespace sc
