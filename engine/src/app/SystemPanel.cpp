#include "app/SystemPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>

#include "app/PanelFormat.h"
#include "app/StarDetails.h"
#include "text/FontAtlas.h"

namespace sc {

using namespace panel;

namespace {

constexpr double kEarthPerJupiterMass = 317.828;
constexpr double kEarthPerJupiterRadius = 11.209;
constexpr double kPi = 3.14159265358979;

const Rgba8 kDim{120, 140, 175, 255};
const Rgba8 kCandidate{170, 185, 210, 255};
const Rgba8 kBrownDwarf{230, 150, 95, 255};
const Rgba8 kHabitable{60, 170, 110, 70};
const Rgba8 kOrbit{110, 140, 200, 130};
const Rgba8 kPlanetDot{200, 220, 255, 255};

std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    return b;
}

std::string formatPeriod(double days) {
    if (!(days > 0)) return "";
    if (days < 1) return sig3(days * 24) + " hours";
    if (days < 1000) return sig3(days) + " days";
    return sig3(days / 365.25) + " years";
}

std::string formatMass(double me, const std::string& kind) {
    if (!(me > 0)) return "";
    std::string v = me >= 50 ? sig3(me / kEarthPerJupiterMass) + " MJup" : sig3(me) + " M⊕";
    if (kind == "msini") v += " min";
    else if (kind == "estimated") v += " est";
    return v;
}

std::string formatRadius(double re) {
    if (!(re > 0)) return "";
    return re >= 4 ? sig3(re / kEarthPerJupiterRadius) + " RJup" : sig3(re) + " R⊕";
}

std::string formatArcsec(double as) {
    if (!(as >= 0)) return "";
    if (as >= 3600) return sig3(as / 3600) + "°";
    if (as >= 60) return sig3(as / 60) + "′";
    return sig3(as) + "″";
}

std::string formatAu(double au) {
    if (!(au > 0)) return "";
    if (au >= 100000) return sig3(au / 63241.077) + " ly";
    return sig3(au) + " AU";
}

// "Proxima Cen b" with host "Proxima Cen" -> "b"; otherwise the full name.
std::string shortPlanetName(const data::Planet& p) {
    if (!p.host.empty() && p.name.size() > p.host.size() + 1 && p.name.compare(0, p.host.size(), p.host) == 0)
        return p.name.substr(p.host.size() + 1);
    return p.name;
}

// "AB" -> {A, B}; "Ba,Bb" -> {Ba, Bb}; "Aa,Ab" -> {Aa, Ab}.
std::pair<std::string, std::string> pairComponents(const std::string& pair) {
    if (auto c = pair.find(','); c != std::string::npos) return {pair.substr(0, c), pair.substr(c + 1)};
    if (pair.size() == 2) return {pair.substr(0, 1), pair.substr(1, 1)};
    return {pair, ""};
}

void fillCircle(TextRenderer& t, float cx, float cy, float r, Rgba8 c) {
    if (r <= 1.0f) {
        t.addRect(cx - r, cy - r, cx + r, cy + r, c);
        return;
    }
    for (float dy = -r + 0.5f; dy < r; dy += 1.0f) {
        float hw = std::sqrt(std::max(r * r - dy * dy, 0.0f));
        t.addRect(cx - hw, cy + dy - 0.5f, cx + hw, cy + dy + 0.5f, c);
    }
}

// Filled ring between radii ri and ro, as horizontal spans.
void dottedCircle(TextRenderer& t, float cx, float cy, float r, float spacing, float dot, Rgba8 c) {
    int n = std::max(12, int(2 * kPi * r / spacing));
    for (int i = 0; i < n; ++i) {
        float a = float(2 * kPi * i / n);
        float x = cx + r * std::cos(a), y = cy + r * std::sin(a);
        t.addRect(x - dot * 0.5f, y - dot * 0.5f, x + dot * 0.5f, y + dot * 0.5f, c);
    }
}

// Deterministic orbital phase for a planet (no epochs in the data; just spreads them out).
float phaseOf(const std::string& name) {
    uint32_t h = 2166136261u;
    for (unsigned char ch : name) h = (h ^ ch) * 16777619u;
    return float(h % 6283) / 1000.0f;
}

struct Context {
    const data::StarRecord* rec = nullptr;
    const data::StarPhysics* phys = nullptr;
    const data::SimbadInfo* simbad = nullptr;
    std::vector<data::Planet> planets;            // copies (the Sun's come from a table)
    std::vector<const data::DoublePair*> pairs;   // physical pairs only
    int opticalPairs = 0;
};

Context gather(const SystemPanelInput& in) {
    Context c;
    const auto& cat = *in.catalog;
    c.rec = &cat.stars[in.index];
    c.phys = in.index < cat.physics.size() ? &cat.physics[in.index] : nullptr;
    if (c.rec->flags & data::StarFlag::Sun) {
        c.planets = solarSystemPlanets();
    } else if (in.extras) {
        for (const data::Planet* p : in.extras->planetsOf(in.index)) c.planets.push_back(*p);
    }
    if (in.extras) {
        c.simbad = in.extras->simbad(in.index);
        std::set<std::string> seen;
        for (const data::DoublePair* d : in.extras->pairsOf(in.index)) {
            if (d->optical) {
                ++c.opticalPairs;
                continue;
            }
            if (!seen.insert(d->pair).second) continue;  // a pair measured under two discoverer codes
            c.pairs.push_back(d);
        }
    }
    return c;
}

}  // namespace

const std::vector<data::Planet>& solarSystemPlanets() {
    // a (AU), period (days), mass and radius (Earth), eccentricity, blackbody equilibrium
    // temperature (K): NASA planetary fact sheets.
    static const std::vector<data::Planet> planets = [] {
        struct Row {
            const char* name;
            double a, p, m, r, e, t;
        };
        const Row rows[] = {
            {"Mercury", 0.387, 87.97, 0.0553, 0.383, 0.2056, 440},
            {"Venus", 0.723, 224.70, 0.815, 0.949, 0.0068, 184},
            {"Earth", 1.000, 365.256, 1.0, 1.0, 0.0167, 254},
            {"Mars", 1.524, 686.98, 0.107, 0.532, 0.0934, 210},
            {"Jupiter", 5.203, 4332.6, 317.8, 11.21, 0.0484, 110},
            {"Saturn", 9.537, 10759, 95.16, 9.45, 0.0539, 81},
            {"Uranus", 19.19, 30687, 14.54, 4.01, 0.0473, 58},
            {"Neptune", 30.07, 60190, 17.15, 3.88, 0.0086, 47},
        };
        std::vector<data::Planet> out;
        for (const Row& r : rows) {
            data::Planet p;
            p.name = r.name;
            p.kind = "planet";
            p.status = "confirmed";
            p.catalog = "solar system";
            p.aAu = r.a;
            p.periodD = r.p;
            p.massEarth = r.m;
            p.massKind = "mass";
            p.radiusEarth = r.r;
            p.ecc = r.e;
            p.eqTempK = r.t;
            p.hostMassMsun = 1.0;
            out.push_back(p);
        }
        return out;
    }();
    return planets;
}

bool SystemPanel::has(const SystemPanelInput& in) const {
    if (!in.catalog || in.index >= in.catalog->stars.size()) return false;
    Context c = gather(in);
    return !c.planets.empty() || !c.pairs.empty();
}

std::vector<uint32_t> SystemPanel::codepoints() {
    std::vector<uint32_t> cps;
    const std::string str = "⊕″′°·–×≈";
    for (size_t i = 0; i < str.size();) cps.push_back(nextCodepoint(str, i));
    return cps;
}

ScreenRect SystemPanel::region(const TextRenderer& text, const View& view, const SystemPanelInput& in) const {
    if (!has(in)) return {};
    return layout(nullptr, text, view, in);
}

void SystemPanel::draw(TextRenderer& text, const View& view, const SystemPanelInput& in) const {
    if (!has(in)) return;
    ScreenRect r = layout(nullptr, text, view, in);
    text.addRect(r.x0, r.y0, r.x1, r.y1, kPanel);
    text.addRect(r.x0, r.y0, r.x0 + 3 * view.pixelScale, r.y1, kHeading);  // accent bar
    layout(&text, text, view, in);
}

ScreenRect SystemPanel::layout(TextRenderer* out, const TextRenderer& text, const View& view,
                               const SystemPanelInput& in) const {
    const FontAtlas& f = text.font();
    const float s = view.pixelScale;
    const float line = std::round(f.lineHeight * 1.25f);
    const float pad = 16 * s;
    const float w = 400 * s;
    const float x0 = 24 * s, y0 = 24 * s;
    const float xl = x0 + pad, xr = x0 + w - pad;
    // Keep clear of the status bar at the bottom.
    const float yLimit = float(view.height) - 110 * s;
    float y = y0 + pad + f.ascent;

    Context c = gather(in);
    const auto* infos = in.info && !in.info->empty() ? in.info : nullptr;
    auto nameOf = [&](uint32_t i) { return starDisplayName(infos ? &(*infos)[i] : nullptr, i); };
    auto put = [&](const std::string& str, float x, Rgba8 col) {
        if (out) out->addText(str, x, y, col, false);
    };
    auto rule = [&](float baseline) {
        float ry = baseline + f.descent + 3 * s;
        if (out) out->addRect(xl, ry, xr, ry + std::max(1.0f, s), kRule);
    };

    std::string star = (c.rec->flags & data::StarFlag::Sun) ? "Sol" : nameOf(in.index);
    put("SYSTEM", xl, kHeading);
    put(star, xl + text.measure("SYSTEM") + 10 * s, kValue);
    y += line;
    rule(y - line);
    y += line * 0.4f;

    // ---- companion stars ------------------------------------------------------------------
    if (!c.pairs.empty()) {
        const std::string& wds = c.pairs.front()->wds;
        auto members = in.extras->systemMembers(wds);
        // SIMBAD's component labels need not match WDS's exactly (Sirius B is "BC" in SIMBAD):
        // exact first, then a member whose label starts with the component, or vice versa.
        auto compName = [&](const std::string& comp) -> std::string {
            for (const auto& [i, cc] : members)
                if (cc == comp) return nameOf(i);
            for (const auto& [i, cc] : members)
                if (!cc.empty() && (cc.rfind(comp, 0) == 0 || comp.rfind(cc, 0) == 0)) return nameOf(i);
            return "";
        };
        std::set<std::string> comps;
        for (const auto* d : c.pairs) {
            auto [a, b] = pairComponents(d->pair);
            comps.insert(a);
            if (!b.empty()) comps.insert(b);
        }
        std::string head = "STARS";
        std::string sub = std::to_string(comps.size()) + " components  ·  WDS " + wds;
        put(head, xl, kKey);
        put(sub, xl + text.measure(head) + 10 * s, kDim);
        y += line;
        if (c.simbad && !c.simbad->wdsComp.empty()) {
            put("This star is component " + c.simbad->wdsComp, xl, kBody);
            y += line;
        }
        int shown = 0;
        for (const auto* d : c.pairs) {
            if (shown == 6 || y > yLimit - 6 * line) break;
            ++shown;
            auto [a, b] = pairComponents(d->pair);
            std::string label = a + (b.empty() ? "" : "–" + b);
            std::string na = compName(a), nb = b.empty() ? "" : compName(b);
            std::string names = na.empty() && nb.empty() ? "" : (na.empty() ? a : na) + "  –  " + (nb.empty() ? b : nb);
            if (!na.empty() && na == nb) names = na + "  (resolved into two)";
            put(label, xl, kKind);
            if (!names.empty()) put(names, xl + 52 * s, kValue);
            y += line;
            std::string facts;
            auto add = [&](const std::string& v) {
                if (!v.empty()) facts += (facts.empty() ? "" : "  ·  ") + v;
            };
            add(formatArcsec(d->sepArcsec) + (d->sepArcsec >= 0 ? " apart" : ""));
            if (d->sepAu > 0) add(formatAu(d->sepAu) + " projected");
            if (d->periodYr > 0) {
                std::string orbit = "orbit " + (d->periodYr >= 1000 ? withCommas(std::llround(d->periodYr / 1000.0) * 1000)
                                                                    : sig3(d->periodYr)) + " yr";
                if (d->aAu > 0) orbit += ", a " + formatAu(d->aAu);
                if (d->ecc >= 0) orbit += ", e " + fmt("%.2f", d->ecc);
                if (d->orbitGrade >= 4) orbit += " (uncertain)";
                add(orbit);
            } else if (d->lastObs > 0) {
                add("last measured " + std::to_string(d->lastObs));
            }
            for (const auto& l : wrapItems(text, facts, xr - (xl + 52 * s))) {
                put(l, xl + 52 * s, kBody);
                y += line;
            }
        }
        if (int more = int(c.pairs.size()) - shown; more > 0) {
            put("+" + std::to_string(more) + " more pairs", xl + 52 * s, kDim);
            y += line;
        }
        if (c.opticalPairs > 0) {
            put(std::to_string(c.opticalPairs) + " chance alignment" + (c.opticalPairs > 1 ? "s" : "") + " not shown",
                xl + 52 * s, kDim);
            y += line;
        }
        y += line * 0.4f;
    }

    // ---- planets ------------------------------------------------------------------------------
    if (!c.planets.empty()) {
        int nConf = 0, nCand = 0, nBd = 0;
        for (const auto& p : c.planets) {
            if (p.kind.find("brown dwarf") != std::string::npos) ++nBd;
            else if (p.status == "candidate") ++nCand;
            else ++nConf;
        }
        std::string sub;
        auto add = [&](int n, const char* one, const char* many) {
            if (n) sub += (sub.empty() ? "" : "  ·  ") + std::to_string(n) + " " + (n == 1 ? one : many);
        };
        add(nConf, "planet", "planets");
        add(nCand, "candidate", "candidates");
        add(nBd, "brown dwarf", "brown dwarfs");
        put("PLANETS", xl, kKey);
        put(sub, xl + text.measure("PLANETS") + 10 * s, kDim);
        y += line;

        const float nameW = std::max(text.measure("Mercury"), text.measure("TOI-0000.00")) + 10 * s;
        int shown = 0;
        // Leave room for the orbit diagram (~240 pt) below the list.
        const float listLimit = yLimit - 250 * s;
        for (const auto& p : c.planets) {
            if (shown == 12 || y > listLimit) break;
            ++shown;
            bool bd = p.kind.find("brown dwarf") != std::string::npos;
            bool cand = p.status == "candidate" || p.status == "controversial";
            Rgba8 col = bd ? kBrownDwarf : cand ? kCandidate : kValue;
            std::string nm = shortPlanetName(p);
            if (text.measure(nm) > nameW - 6 * s) nm = p.name.substr(0, 12);
            put(nm, xl, col);
            std::string facts;
            auto addf = [&](const std::string& v) {
                if (!v.empty()) facts += (facts.empty() ? "" : "  ·  ") + v;
            };
            addf(formatMass(p.massEarth, p.massKind));
            addf(formatRadius(p.radiusEarth));
            addf(formatPeriod(p.periodD));
            if (p.aAu > 0) addf(sig3(p.aAu) + " AU");
            if (p.eqTempK > 0) addf(withCommas(std::llround(p.eqTempK)) + " K");
            std::string tag;
            if (bd) tag = "brown dwarf";
            else if (p.status == "candidate") tag = p.catalog == "toi" ? "TESS candidate" : "candidate";
            else if (p.status == "controversial") tag = "disputed";
            if (!tag.empty()) facts += (facts.empty() ? "" : "  ·  ") + tag;
            auto lines = wrapItems(text, facts.empty() ? "no parameters published" : facts, xr - (xl + nameW));
            for (const auto& l : lines) {
                put(l, xl + nameW, cand ? kCandidate : kBody);
                y += line;
            }
        }
        if (int more = int(c.planets.size()) - shown; more > 0) {
            put("+" + std::to_string(more) + " more", xl + nameW, kDim);
            y += line;
        }
        {
            // Discovery note for the first confirmed planet (how it was found).
            const data::Planet* first = nullptr;
            for (const auto& p : c.planets)
                if (p.status == "confirmed" && !p.method.empty() && p.discYear > 0 &&
                    (!first || p.discYear < first->discYear))
                    first = &p;
            if (first && first->discYear > 0) {
                std::string method = first->method;
                std::transform(method.begin(), method.end(), method.begin(),
                               [](unsigned char ch) { return char(std::tolower(ch)); });
                std::string note = "First found " + std::to_string(first->discYear) + " by " + method;
                put(note, xl, kDim);
                y += line;
            }
        }
        y += line * 0.3f;

        // ---- orbit diagram (top-down, log scale) ---------------------------------------------
        const float L = c.phys ? std::max(c.phys->luminosityLsun, 1e-5f) : 1.0f;
        const double hostMass = c.planets.front().hostMassMsun > 0 ? c.planets.front().hostMassMsun
                                                                   : double(massFromLuminosity(L));
        struct Orb {
            double a;
            const data::Planet* p;
        };
        std::vector<Orb> orbs;
        for (const auto& p : c.planets) {
            double a = p.aAu;
            if (!(a > 0) && p.periodD > 0) a = std::cbrt(hostMass * std::pow(p.periodD / 365.25, 2.0));
            if (a > 0) orbs.push_back({a, &p});
        }
        // Habitable zone (conservative, Kasting et al. 1993 / Kopparapu et al. 2013, roughly):
        // where an Earth-like planet could keep liquid water.
        const double hzIn = std::sqrt(L / 1.1), hzOut = std::sqrt(L / 0.53);
        if (!orbs.empty()) {
            double amin = hzIn, amax = hzOut;
            for (const auto& o : orbs) amin = std::min(amin, o.a), amax = std::max(amax, o.a);
            amin /= 1.8;
            amax *= 1.25;
            if (amax / amin < 20) amin = amax / 20;
            const float size = std::min(220 * s, xr - xl);
            const float cx = (xl + xr) * 0.5f, cy = y + size * 0.5f;
            const float R = size * 0.5f - 4 * s, r0 = 10 * s;
            auto radius = [&](double a) {
                return r0 + float((std::log10(a) - std::log10(amin)) / (std::log10(amax) - std::log10(amin))) * (R - r0);
            };
            if (out) {
                out->addRect(xl, y, xr, y + size, kPlot);
                // Habitable zone annulus.
                float hi = radius(hzIn), ho = radius(hzOut);
                fillAnnulus(*out, cx, cy, hi, ho, kHabitable);
                // Scale rings at decades of AU.
                for (int e = -3; e <= 4; ++e) {
                    double a = std::pow(10.0, e);
                    if (a < amin || a > amax) continue;
                    float rr = radius(a);
                    dottedCircle(*out, cx, cy, rr, 9 * s, 1.0f * s, kRegion);
                    std::string lab = (e < 0 ? fmt("%g", a) : withCommas(std::llround(a))) + " AU";
                    out->addText(lab, cx + 3 * s, cy - rr - 3 * s, kAxis, false);
                }
                // Orbits and planets.
                for (const auto& o : orbs) {
                    float rr = radius(o.a);
                    bool bd = o.p->kind.find("brown dwarf") != std::string::npos;
                    bool cand = o.p->status != "confirmed";
                    dottedCircle(*out, cx, cy, rr, 4 * s, 1.0f * s, cand ? Rgba8{110, 130, 170, 90} : kOrbit);
                    float ph = phaseOf(o.p->name);
                    float px = cx + rr * std::cos(ph), py = cy + rr * std::sin(ph);
                    double re = o.p->radiusEarth > 0 ? o.p->radiusEarth
                                                     : o.p->massEarth > 0 ? std::pow(o.p->massEarth, 0.4) : 1.0;
                    float dot = std::clamp(float(1.6 + 1.2 * std::log2(1.0 + re)), 1.6f, 6.0f) * s;
                    fillCircle(*out, px, py, dot, bd ? kBrownDwarf : cand ? kCandidate : kPlanetDot);
                }
                // The star.
                const auto& rc = *c.rec;
                fillCircle(*out, cx, cy, 5 * s, Rgba8{rc.r, rc.g, rc.b, 255});
                out->addText("habitable zone", xl + 6 * s, y + size - 6 * s, Rgba8{90, 200, 135, 255}, false);
                const char* scale = "log scale  ·  orbits as circles";
                out->addText(scale, xr - 6 * s - text.measure(scale), y + size - 6 * s, kAxis, false);
            }
            y += size + line * 0.6f;
        }
    }

    float bottom = y - line + f.descent + pad;
    return {x0, y0, x0 + w, bottom};
}

}  // namespace sc
