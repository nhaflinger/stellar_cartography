#include "app/BodyDetails.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>

#include "app/PanelFormat.h"

namespace sc {

using namespace panel;

namespace {

constexpr double kEarthRadiusKm = 6371.0;
constexpr double kEarthMassKg = 5.9722e24;
constexpr double kG = 6.6743e-11;

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string km(double v) { return withCommas((long long)std::llround(v)) + " km"; }

std::string duration(double hours) {
    const double h = std::abs(hours);
    if (h < 48) return fmt("%.2f hours", h);
    if (h < 24 * 800) return fmt("%.2f days", h / 24);
    return fmt("%.1f years", h / 24 / 365.25);
}

std::string auOrKm(double au) {
    return au < 0.02 ? km(au * data::kAuKm) : fmt(au < 10 ? "%.3f AU" : "%.1f AU", au);
}

}  // namespace

std::vector<uint32_t> BodyDetailsPanel::codepoints() {
    std::set<uint32_t> cps;
    const std::string s = "·×⊕°–²³−";
    for (size_t i = 0; i < s.size();) cps.insert(nextCodepoint(s, i));
    return {cps.begin(), cps.end()};
}

ScreenRect BodyDetailsPanel::region(const TextRenderer& text, const View& view, const BodyDetailsInput& in) const {
    return layout(nullptr, text, view, in);
}

void BodyDetailsPanel::draw(TextRenderer& text, const View& view, const BodyDetailsInput& in) const {
    ScreenRect r = layout(nullptr, text, view, in);
    text.addRect(r.x0, r.y0, r.x1, r.y1, kPanel);
    text.addRect(r.x1 - 3 * view.pixelScale, r.y0, r.x1, r.y1, kHeading);  // accent bar
    layout(&text, text, view, in);
}

ScreenRect BodyDetailsPanel::layout(TextRenderer* out, const TextRenderer& text, const View& view,
                                    const BodyDetailsInput& in) const {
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

    const SolarBodies& bodies = *in.bodies;
    const data::Body& b = bodies.body(in.record);

    put(b.name, xl, kHeading);
    y += line;
    {
        std::string kind = bodies.kindLabel(b);
        if (!b.category.empty()) kind += "  ·  " + b.category;
        for (const auto& l : wrap(text, kind, xr - xl)) {
            put(l, xl, kKind);
            y += line;
        }
    }
    rule(y - line);
    y += line * 0.6f;

    std::vector<std::pair<std::string, std::string>> rows;
    std::string note;
    if (b.planet) {
        exoplanetRows(b, bodies, in, rows, note);
    } else {
        solarRows(b, bodies, in, rows, note);
    }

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
    for (const auto& l : wrap(text, note, xr - xl)) {
        put(l, xl, kBody);
        y += line;
    }
    return {x0, y0, x0 + w, y - f.ascent + pad};
}

void BodyDetailsPanel::exoplanetRows(const data::Body& b, const SolarBodies& bodies, const BodyDetailsInput& in,
                                     std::vector<std::pair<std::string, std::string>>& rows, std::string& note) {
    const data::Planet& p = *b.planet;
    const bool estR = std::isnan(p.radiusEarth);
    rows.push_back({"Size", fmt("%.3g", b.radiusKm / kEarthRadiusKm) + " × Earth  ·  " + km(b.radiusKm) +
                                (estR ? " (estimated from its mass)" : "")});
    if (!std::isnan(b.massKg)) {
        std::string v = fmt("%.3g", b.massKg / kEarthMassKg) + " × Earth";
        if (b.massKg / kEarthMassKg > 30) v += "  ·  " + fmt("%.3g", b.massKg / kEarthMassKg / 317.83) + " × Jupiter";
        if (p.massKind == "msini") v += " (at least)";
        else if (p.massKind == "estimated") v += " (estimated)";
        rows.push_back({"Mass", v});
    }
    if (!std::isnan(p.densityGcc) && p.massKind == "mass" && !estR)
        rows.push_back({"Density", fmt("%.2f g/cm³", p.densityGcc)});
    const double teq = !std::isnan(p.eqTempK) ? p.eqTempK : p.eqTempEstK;
    if (!std::isnan(teq)) {
        std::string v = fmt("%.0f K", teq) + "  ·  " + fmt("%.0f °C", teq - 273.15) + " (equilibrium";
        v += std::isnan(p.eqTempK) ? ", estimated)" : ")";
        rows.push_back({"Temperature", v});
    }
    if (!std::isnan(p.insolEarth)) rows.push_back({"Starlight", fmt(p.insolEarth < 10 ? "%.2f" : "%.0f", p.insolEarth) + " × Earth's"});
    const data::ExoPlanets& exo = *bodies.exoplanets();
    const size_t k = bodies.exoIndex(in.record);
    const double period = exo.periodDays(k);
    rows.push_back({"Orbit", auOrKm(b.a) + " from " + p.host + "  ·  " + duration(period * 24)});
    {
        std::string v = "eccentricity " + (std::isnan(p.ecc) ? std::string("unknown") : fmt("%.3f", b.e));
        if (!std::isnan(p.inclDeg)) v += "  ·  inclination " + fmt("%.1f°", p.inclDeg) + " to our line of sight";
        rows.push_back({"", v});
    }
    rows.push_back({"Rotation", b.synchronous ? "assumed tidally locked: one face to its star" : "unknown (shown spinning)"});
    std::string disc = p.discYear > 0 ? std::to_string(p.discYear) : "";
    if (!p.method.empty()) disc += (disc.empty() ? "" : "  ·  ") + p.method;
    if (!p.facility.empty()) disc += "  ·  " + p.facility;
    if (!disc.empty()) rows.push_back({"Discovered", disc});
    if (p.status != "confirmed" && !p.status.empty()) rows.push_back({"Status", p.status});
    const double rStar = length(b.posAu);
    rows.push_back({"From its star", auOrKm(rStar)});
    rows.push_back({"Camera", formatDistance(length(bodies.positionPc(in.record) - in.eye)) + " away"});
    note = "Source: " + b.source + ". Its size, orbit and period are measured; the orbit's orientation (except its "
           "tilt to our line of sight, where known) and the planet's place on it are not known and are illustrative. "
           "No exoplanet's surface has been seen: this one is an illustration of a " + b.category +
           ", made from Solar System terrain and clouds.";
}

void BodyDetailsPanel::solarRows(const data::Body& b, const SolarBodies& bodies, const BodyDetailsInput& in,
                                 std::vector<std::pair<std::string, std::string>>& rows, std::string& note) {
    const data::SolarSystem& ss = bodies.system();
    const int self = bodies.bodyOf(in.record);
    if (!std::isnan(b.radiusKm)) {
        std::string v = km(b.radiusKm) + " radius";
        if (b.radiusKm > 1000) v += "  ·  " + fmt("%.3g", b.radiusKm / kEarthRadiusKm) + " × Earth";
        rows.push_back({"Size", v});
    }
    if (b.ellipsoid())
        rows.push_back({"Shape", withCommas((long long)std::llround(2 * b.shapeKm[0])) + " × " +
                                     withCommas((long long)std::llround(2 * b.shapeKm[1])) + " × " +
                                     km(2 * b.shapeKm[2]) + (b.shapeFile.empty() ? " (an ellipsoid)" : " (shape model)")});
    if (!std::isnan(b.massKg)) {
        rows.push_back({"Mass", fmt("%.3g kg", b.massKg) + "  ·  " + fmt("%.3g", b.massKg / kEarthMassKg) + " × Earth"});
        if (!std::isnan(b.radiusKm)) {
            const double r = b.radiusKm * 1000.0;
            const double density = b.massKg / (4.0 / 3.0 * kPi * r * r * r) / 1000.0;
            const double g = kG * b.massKg / (r * r);
            rows.push_back({"Density", fmt("%.2f g/cm³", density) + "  ·  gravity " + fmt(g < 1 ? "%.2f" : "%.1f", g) + " m/s²"});
        }
    }
    if (!std::isnan(b.albedo)) rows.push_back({"Albedo", fmt("%.2f", b.albedo) + " (geometric)"});

    // Orbit.
    const double period = ss.orbitalPeriodDays(size_t(self));
    const std::string around = b.parent >= 0 ? ss.body(size_t(b.parent)).name : "the Sun";
    if (b.hyperbolic()) {  // a < 0: no period; the closest approach is a (1 - e)
        rows.push_back({"Orbit", "hyperbolic: passing through, unbound to " + around});
        rows.push_back({"", "perihelion " + auOrKm(b.a * (1.0 - b.e))});
    } else {
        rows.push_back({"Orbit", auOrKm(b.a) + " from " + around + "  ·  " + duration(period * 24)});
    }
    {
        const double i = b.incl;
        std::string v = "eccentricity " + fmt("%.3f", b.e) + "  ·  inclination " + fmt("%.1f°", i);
        if (i > 90) v += " (retrograde)";
        rows.push_back({"", v});
    }
    if (!std::isnan(b.rotPeriodH)) {
        std::string v = b.synchronous || (b.parent >= 0 && !b.hyperbolic() && std::abs(std::abs(b.rotPeriodH) - period * 24) < 0.01 * period * 24)
                            ? "synchronous: keeps one face to " + around
                            : duration(b.rotPeriodH) + (b.rotPeriodH < 0 ? " (retrograde)" : "");
        if (b.rotationModel == "chaotic") v = "tumbles chaotically (drawn without spin)";
        else if (b.rotationModel == "approximate") v += " (pole and phase approximate)";
        else if (b.rotationModel == "published pole and period") v += " (phase on this date approximate)";
        rows.push_back({"Rotation", v});
    } else if (b.rotationModel == "chaotic") {
        rows.push_back({"Rotation", "tumbles chaotically (drawn without spin)"});
    }
    if (!b.moons.empty()) {
        std::string v;
        for (int m : b.moons) v += (v.empty() ? "" : "  ·  ") + ss.body(size_t(m)).name;
        rows.push_back({b.moons.size() == 1 ? "Moon" : "Moons", v});
    }

    // Where it is now.
    const double rSun = length(b.posAu);
    const double lightMin = rSun * 499.004784 / 60.0;
    rows.push_back({"From the Sun", fmt(rSun < 10 ? "%.3f AU" : "%.2f AU", rSun) + "  ·  sunlight takes " +
                                        (lightMin < 120 ? fmt("%.1f min", lightMin) : fmt("%.1f hours", lightMin / 60))});
    const int earth = ss.find("earth");
    if (earth >= 0 && earth != self) {
        const DVec3 e = ss.body(size_t(earth)).posAu;
        rows.push_back({"From Earth", auOrKm(length(b.posAu - e))});
        const double m = bodies.apparentMagnitude(b, e);
        if (m < 40) rows.push_back({"Apparent mag", fmt("%.1f", m) + " from Earth"});
    }
    rows.push_back({"Camera", formatDistance(length(bodies.positionPc(in.record) - in.eye)) + " away"});
    note = "Source: " + b.source + ".";
    if (b.texture.empty()) note += " No global image map exists; shown in its mean colour.";
    else if (b.syntheticTexture)
        note += " No spacecraft has imaged it: the surface is illustrative, in its measured colour.";
}

}  // namespace sc
