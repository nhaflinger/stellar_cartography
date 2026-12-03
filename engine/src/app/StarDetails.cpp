#include "app/StarDetails.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iterator>
#include <cstdio>
#include <unordered_map>

#include "app/PanelFormat.h"
#include "text/FontAtlas.h"

namespace sc {

using namespace panel;

namespace {

// ---- reference data ------------------------------------------------------------------------

// Main sequence, (Teff K, M_V). Pecaut & Mamajek (2013) "Modern Mean Dwarf Stellar Color and
// Effective Temperature Sequence", abridged.
constexpr float kMainSequence[][2] = {
    {2810, 16.6}, {3060, 14.3}, {3210, 12.6}, {3430, 11.1}, {3560, 10.3}, {3850, 8.9},   {4050, 8.1},
    {4440, 7.4},  {5270, 5.9},  {5490, 5.5},  {5770, 4.8},  {5920, 4.4},  {6510, 3.4},   {7220, 2.5},
    {8180, 1.95}, {9700, 1.1},  {10700, 0.5}, {12500, -0.25}, {15700, -1.2}, {20600, -2.3}, {31500, -3.9},
    {41400, -5.0},
};

// HR diagram axes.
constexpr float kHotT = 40000, kCoolT = 2400;
constexpr float kBrightM = -9, kFaintM = 17;

float hrU(float teff) {
    return (std::log10(kHotT) - std::log10(teff)) / (std::log10(kHotT) - std::log10(kCoolT));
}
float hrV(float absMag) { return (absMag - kBrightM) / (kFaintM - kBrightM); }

const char* classColour(char c) {
    switch (c) {
        case 'O': return "blue";
        case 'B': return "blue-white";
        case 'A': return "white";
        case 'F': return "yellow-white";
        case 'G': return "yellow";
        case 'K': return "orange";
        case 'M': return "red";
        case 'C': case 'N': case 'R': return "carbon star";
        case 'S': return "S-type";
        case 'W': return "Wolf-Rayet";
        case 'L': case 'T': case 'Y': return "brown dwarf";
        default: return nullptr;
    }
}

char classFromTeff(float t) {
    if (t >= 30000) return 'O';
    if (t >= 10000) return 'B';
    if (t >= 7500) return 'A';
    if (t >= 6000) return 'F';
    if (t >= 5200) return 'G';
    if (t >= 3700) return 'K';
    return 'M';
}

struct ParsedType {
    char cls = 0;
    std::string lum;
};

// Morgan-Keenan spectral type -> class letter and luminosity class. Handles the forms in Hipparcos
// era catalogues: "G2V", "K0III-IV", "M1-2Ia-Iab", "B8Ia", "DA2", "sdB5", "dM3", "gK0".
ParsedType parseSpectralType(const std::string& raw) {
    ParsedType p;
    std::string s = raw;
    s.erase(0, s.find_first_not_of(' '));
    if (s.empty()) return p;
    if (s[0] == 'D' && s.size() > 1 && std::string("ABOQZCX").find(s[1]) != std::string::npos) {
        p.lum = "D";  // white dwarf
        return p;
    }
    size_t i = 0;
    if (s.rfind("sd", 0) == 0) { p.lum = "VI"; i = 2; }
    else if (s.size() > 1 && std::isupper((unsigned char)s[1])) {
        if (s[0] == 'd') { p.lum = "V"; i = 1; }        // Mount Wilson prefixes
        else if (s[0] == 'g') { p.lum = "III"; i = 1; }
        else if (s[0] == 'c') { p.lum = "I"; i = 1; }
    }
    const std::string classes = "OBAFGKMLTYCSNRW";
    while (i < s.size() && classes.find(s[i]) == std::string::npos) {
        if (std::islower((unsigned char)s[i]) || s[i] == ' ') ++i;  // skip prefixes like "k", "h"
        else return p;
    }
    if (i >= s.size()) return p;
    p.cls = s[i++];
    // Subtype: digits, decimals, ranges ("1-2", "5/6").
    while (i < s.size()) {
        if (std::isdigit((unsigned char)s[i]) || s[i] == '.') ++i;
        else if ((s[i] == '-' || s[i] == '/') && i + 1 < s.size() && std::isdigit((unsigned char)s[i + 1])) ++i;
        else break;
    }
    while (i < s.size() && s[i] == ' ') ++i;
    if (!p.lum.empty()) return p;
    static const char* kLum[] = {"III", "II", "IV", "Iab", "Ia0", "Ia", "Ib", "VII", "VI", "V", "I"};
    for (const char* l : kLum)
        if (s.compare(i, std::strlen(l), l) == 0) {
            p.lum = l;
            if (p.lum == "Ia0") p.lum = "Ia";
            break;
        }
    return p;
}

enum class Kind { Unknown, MainSequence, Subgiant, Giant, BrightGiant, Supergiant, Subdwarf, WhiteDwarf };

Kind kindFromLum(const std::string& l) {
    if (l == "V") return Kind::MainSequence;
    if (l == "IV") return Kind::Subgiant;
    if (l == "III") return Kind::Giant;
    if (l == "II") return Kind::BrightGiant;
    if (l == "I" || l == "Ia" || l == "Iab" || l == "Ib") return Kind::Supergiant;
    if (l == "VI") return Kind::Subdwarf;
    if (l == "VII" || l == "D") return Kind::WhiteDwarf;
    return Kind::Unknown;
}

// From the offset to the main sequence (dM < 0: brighter) when there is no luminosity class.
Kind kindFromHr(float dM, float absMag, float teff) {
    if (dM > 4.0f) return Kind::WhiteDwarf;
    if (dM > 1.5f) return Kind::Subdwarf;
    if (dM >= -1.0f) return Kind::MainSequence;
    if (absMag <= -5.0f) return Kind::Supergiant;
    if (absMag <= -2.5f) return Kind::BrightGiant;
    if (dM > -2.5f && teff >= 4500) return Kind::Subgiant;
    return Kind::Giant;
}

std::string kindName(Kind k, char cls) {
    bool hot = cls == 'O' || cls == 'B';
    switch (k) {
        case Kind::MainSequence:
            switch (cls) {
                case 'O': case 'B': return "Blue main-sequence star";
                case 'A': return "White main-sequence star";
                case 'F': return "Yellow-white main-sequence star";
                case 'G': return "Yellow dwarf (main sequence)";
                case 'K': return "Orange dwarf (main sequence)";
                case 'M': return "Red dwarf (main sequence)";
                default: return "Main-sequence star";
            }
        case Kind::Subgiant: return "Subgiant";
        case Kind::Giant:
            if (cls == 'M') return "Red giant";
            if (cls == 'K') return "Orange giant";
            if (cls == 'G' || cls == 'F') return "Yellow giant";
            return hot ? "Blue giant" : "Giant";
        case Kind::BrightGiant: return hot ? "Blue bright giant" : "Bright giant";
        case Kind::Supergiant:
            if (cls == 'M' || cls == 'K') return "Red supergiant";
            if (cls == 'G' || cls == 'F') return "Yellow supergiant";
            if (cls == 'A') return "White supergiant";
            return hot ? "Blue supergiant" : "Supergiant";
        case Kind::Subdwarf: return "Subdwarf";
        case Kind::WhiteDwarf: return "White dwarf";
        default: return "Star";
    }
}

const char* kindExplanation(Kind k) {
    switch (k) {
        case Kind::MainSequence:
            return "Fusing hydrogen into helium in its core, as the Sun does. Stars spend about 90% of "
                   "their lives on the main sequence.";
        case Kind::Subgiant:
            return "Its core hydrogen is running out: the star is expanding and brightening as it "
                   "leaves the main sequence.";
        case Kind::Giant:
            return "Core hydrogen is exhausted. The outer layers have swollen to many times their "
                   "former size and cooled; the core may now burn helium.";
        case Kind::BrightGiant:
            return "An evolved star between the giants and supergiants in luminosity, usually of "
                   "intermediate to high mass.";
        case Kind::Supergiant:
            return "A massive star late in its short life, burning heavier elements in its core. "
                   "Most will end as core-collapse supernovae.";
        case Kind::Subdwarf:
            return "Fainter than the main sequence at its temperature: usually an old star poor in "
                   "heavy elements.";
        case Kind::WhiteDwarf:
            return "The exposed core of a dead Sun-like star, about the size of the Earth. No longer "
                   "fusing, it slowly cools.";
        default: return "";
    }
}

// Rough main-sequence mass from luminosity (piecewise mass-luminosity relation), solar units.
}  // namespace

// ---- classification ----------------------------------------------------------------------------

float mainSequenceAbsMag(float teff) {
    constexpr size_t n = std::size(kMainSequence);
    if (teff <= kMainSequence[0][0]) return kMainSequence[0][1];
    if (teff >= kMainSequence[n - 1][0]) return kMainSequence[n - 1][1];
    float lt = std::log10(teff);
    for (size_t i = 1; i < n; ++i)
        if (teff <= kMainSequence[i][0]) {
            float l0 = std::log10(kMainSequence[i - 1][0]), l1 = std::log10(kMainSequence[i][0]);
            float t = (lt - l0) / (l1 - l0);
            return kMainSequence[i - 1][1] + t * (kMainSequence[i][1] - kMainSequence[i - 1][1]);
        }
    return kMainSequence[n - 1][1];
}

StarClassification classifyStar(const std::string& spectralType, float teff, float absMag) {
    StarClassification c;
    ParsedType p = parseSpectralType(spectralType);
    c.spectralClass = p.cls ? p.cls : (teff > 0 ? classFromTeff(teff) : 0);
    c.luminosityClass = p.lum;

    float dM = teff > 0 ? absMag - mainSequenceAbsMag(teff) : 0.0f;
    Kind k = kindFromLum(p.lum);
    if (k == Kind::Unknown && teff > 0) {
        k = kindFromHr(dM, absMag, teff);
        c.inferred = true;
    }
    c.mainSequence = k == Kind::MainSequence;
    c.kind = kindName(k, c.spectralClass);
    c.explanation = kindExplanation(k);

    if (teff > 0) {
        char b[160];
        if (std::fabs(dM) <= 0.8f) {
            const char* part = teff >= 7500 ? "upper part: hotter and more massive than the Sun"
                             : teff >= 5200 ? "middle, alongside the Sun"
                             : teff >= 3900 ? "lower part: cooler and smaller than the Sun"
                                            : "lower end, among the red dwarfs";
            std::snprintf(b, sizeof b, "On the main sequence, %s", part);
        } else {
            double factor = std::pow(10.0, 0.4 * std::fabs(dM));
            std::snprintf(b, sizeof b, "%s times %s than a main-sequence star of its temperature",
                          sig3(factor).c_str(), dM < 0 ? "more luminous" : "fainter");
        }
        c.hrPosition = b;
    }
    return c;
}

// ---- names -------------------------------------------------------------------------------------

std::string constellationName(const std::string& a) {
    static const std::unordered_map<std::string, const char*> names = {
        {"And", "Andromeda"}, {"Ant", "Antlia"}, {"Aps", "Apus"}, {"Aqr", "Aquarius"}, {"Aql", "Aquila"},
        {"Ara", "Ara"}, {"Ari", "Aries"}, {"Aur", "Auriga"}, {"Boo", "Boötes"}, {"Cae", "Caelum"},
        {"Cam", "Camelopardalis"}, {"Cnc", "Cancer"}, {"CVn", "Canes Venatici"}, {"CMa", "Canis Major"},
        {"CMi", "Canis Minor"}, {"Cap", "Capricornus"}, {"Car", "Carina"}, {"Cas", "Cassiopeia"},
        {"Cen", "Centaurus"}, {"Cep", "Cepheus"}, {"Cet", "Cetus"}, {"Cha", "Chamaeleon"}, {"Cir", "Circinus"},
        {"Col", "Columba"}, {"Com", "Coma Berenices"}, {"CrA", "Corona Australis"}, {"CrB", "Corona Borealis"},
        {"Crv", "Corvus"}, {"Crt", "Crater"}, {"Cru", "Crux"}, {"Cyg", "Cygnus"}, {"Del", "Delphinus"},
        {"Dor", "Dorado"}, {"Dra", "Draco"}, {"Equ", "Equuleus"}, {"Eri", "Eridanus"}, {"For", "Fornax"},
        {"Gem", "Gemini"}, {"Gru", "Grus"}, {"Her", "Hercules"}, {"Hor", "Horologium"}, {"Hya", "Hydra"},
        {"Hyi", "Hydrus"}, {"Ind", "Indus"}, {"Lac", "Lacerta"}, {"Leo", "Leo"}, {"LMi", "Leo Minor"},
        {"Lep", "Lepus"}, {"Lib", "Libra"}, {"Lup", "Lupus"}, {"Lyn", "Lynx"}, {"Lyr", "Lyra"},
        {"Men", "Mensa"}, {"Mic", "Microscopium"}, {"Mon", "Monoceros"}, {"Mus", "Musca"}, {"Nor", "Norma"},
        {"Oct", "Octans"}, {"Oph", "Ophiuchus"}, {"Ori", "Orion"}, {"Pav", "Pavo"}, {"Peg", "Pegasus"},
        {"Per", "Perseus"}, {"Phe", "Phoenix"}, {"Pic", "Pictor"}, {"Psc", "Pisces"}, {"PsA", "Piscis Austrinus"},
        {"Pup", "Puppis"}, {"Pyx", "Pyxis"}, {"Ret", "Reticulum"}, {"Sge", "Sagitta"}, {"Sgr", "Sagittarius"},
        {"Sco", "Scorpius"}, {"Scl", "Sculptor"}, {"Sct", "Scutum"}, {"Ser", "Serpens"}, {"Sex", "Sextans"},
        {"Tau", "Taurus"}, {"Tel", "Telescopium"}, {"Tri", "Triangulum"}, {"TrA", "Triangulum Australe"},
        {"Tuc", "Tucana"}, {"UMa", "Ursa Major"}, {"UMi", "Ursa Minor"}, {"Vel", "Vela"}, {"Vir", "Virgo"},
        {"Vol", "Volans"}, {"Vul", "Vulpecula"},
    };
    auto it = names.find(a);
    return it == names.end() ? a : it->second;
}

std::string starDisplayName(const data::StarInfo* info, uint32_t index) {
    if (info) {
        if (!info->name.empty()) return info->name;
        if (!info->designation.empty()) return info->designation;
        if (info->hip) return "HIP " + std::to_string(info->hip);
        if (info->hd) return "HD " + std::to_string(info->hd);
    }
    return "Star #" + std::to_string(index);
}

// ---- panel -------------------------------------------------------------------------------------

StarDetailsPanel::StarDetailsPanel(const data::StarCatalog& cat) {
    if (cat.physics.size() != cat.stars.size()) return;
    // A uniform subsample keeps the plot legible and cheap (the catalogue is magnitude-sorted, so a
    // stride samples every part of the diagram).
    const size_t target = 14000;
    size_t stride = std::max<size_t>(1, cat.stars.size() / target);
    for (size_t i = 0; i < cat.stars.size(); i += stride) {
        const auto& s = cat.stars[i];
        float t = cat.physics[i].teffK;
        // Skip the Sun (marked separately when selected) and stars whose colour, and so temperature,
        // was guessed: they pile up in artificial columns.
        if (!(t > 0) || (s.flags & (data::StarFlag::Sun | data::StarFlag::EstimatedColor))) continue;
        float u = hrU(t), v = hrV(s.absMag);
        if (u < 0 || u > 1 || v < 0 || v > 1) continue;
        hrPoints_.push_back({u, v, Rgba8{s.r, s.g, s.b, 120}});
    }
}

std::vector<uint32_t> StarDetailsPanel::codepoints() {
    std::vector<uint32_t> cps;
    const std::string str = "·×~–ö";
    for (size_t i = 0; i < str.size();) cps.push_back(nextCodepoint(str, i));
    return cps;
}

ScreenRect StarDetailsPanel::region(const TextRenderer& text, const View& view, const StarDetailsInput& in) const {
    return layout(nullptr, text, view, in);
}

void StarDetailsPanel::draw(TextRenderer& text, const View& view, const StarDetailsInput& in) const {
    ScreenRect r = layout(nullptr, text, view, in);
    text.addRect(r.x0, r.y0, r.x1, r.y1, kPanel);
    text.addRect(r.x1 - 3 * view.pixelScale, r.y0, r.x1, r.y1, kHeading);  // accent bar
    layout(&text, text, view, in);
}

ScreenRect StarDetailsPanel::layout(TextRenderer* out, const TextRenderer& text, const View& view,
                                    const StarDetailsInput& in) const {
    const FontAtlas& f = text.font();
    const float s = view.pixelScale;
    const float line = std::round(f.lineHeight * 1.25f);
    const float pad = 16 * s;
    const float w = 390 * s;
    const float x0 = float(view.width) - 24 * s - w, y0 = 24 * s;
    const float xl = x0 + pad, xr = x0 + w - pad;
    float y = y0 + pad + f.ascent;

    const auto& rec = *in.record;
    const data::StarInfo* info = in.info;
    float teff = in.physics ? in.physics->teffK : 0.0f;
    StarClassification cls = classifyStar(info ? info->spectralType : "", teff, rec.absMag);

    auto put = [&](const std::string& str, float x, Rgba8 c) {
        if (out) out->addText(str, x, y, c, false);
    };
    auto rule = [&](float baseline) {  // under the text line at baseline
        float ry = baseline + f.descent + 3 * s;
        if (out) out->addRect(xl, ry, xr, ry + std::max(1.0f, s), kRule);
    };

    // Title block.
    std::string title = starDisplayName(info, in.index);
    if (rec.flags & data::StarFlag::Sun) title = "Sol (the Sun)";
    put(title, xl, kHeading);
    y += line;
    std::vector<std::string> ids;
    std::vector<std::string> idKeys;  // "HD 48915A" and "HD 48915" are one entry
    auto addId = [&](const std::string& id) {
        if (id.empty() || id == title) return;
        std::string key = id;
        while (!key.empty() && std::isupper((unsigned char)key.back()) && key.size() > 1 &&
               std::isdigit((unsigned char)key[key.size() - 2]))
            key.pop_back();
        if (std::find(idKeys.begin(), idKeys.end(), key) != idKeys.end()) return;
        idKeys.push_back(key);
        ids.push_back(id);
    };
    if (info) {
        if (!info->name.empty()) addId(info->designation);
    }
    if (in.simbad) {
        // Other proper names, then the readable catalogue identifiers SIMBAD lists (its Bayer
        // forms like "* alf Cen" duplicate the designation above, so they are left out).
        for (const auto& n : in.simbad->names)
            if (!info || n != info->name) addId(n);
        int nCat = 0;
        for (const auto& a : in.simbad->aliases) {
            if (a.rfind("NAME ", 0) == 0 || a.rfind("* ", 0) == 0 || a.rfind("V* ", 0) == 0 || a.rfind("TIC ", 0) == 0 ||
                a.rfind("2MASS", 0) == 0 || a.rfind("WDS ", 0) == 0)
                continue;
            if (nCat++ < 7) addId(a);
        }
    } else if (info) {
        if (info->hip) addId("HIP " + std::to_string(info->hip));
        if (info->hd) addId("HD " + std::to_string(info->hd));
    }
    if (!ids.empty()) {
        // Wrap between identifiers, never inside one ("HR 2491").
        const std::string sep = "  ·  ";
        std::string cur;
        for (const auto& id : ids) {
            std::string trial = cur.empty() ? id : cur + sep + id;
            if (!cur.empty() && text.measure(trial) > xr - xl) {
                put(cur, xl, kKey);
                y += line;
                cur = id;
            } else {
                cur = trial;
            }
        }
        put(cur, xl, kKey);
        y += line;
    }
    if (info && !info->constellation.empty()) {
        put("in " + constellationName(info->constellation), xl, kKey);
        y += line;
    }
    rule(y - line);
    y += line * 0.6f;

    // What it is.
    put(cls.kind, xl, kKind);
    if (in.simbad && !in.simbad->otypeLabel.empty()) {
        std::string t = in.simbad->otypeLabel;
        if (!t.empty()) t[0] = char(std::tolower((unsigned char)t[0]));
        put("SIMBAD: " + t, xl + text.measure(cls.kind) + 12 * s, kKey);
    }
    y += line;
    if (cls.inferred)
        for (const auto& l : wrap(text, "(no luminosity class catalogued: kind estimated from brightness and colour)", xr - xl)) {
            put(l, xl, kKey);
            y += line;
        }
    for (const auto& l : wrap(text, cls.explanation, xr - xl)) {
        put(l, xl, kBody);
        y += line;
    }
    y += line * 0.4f;

    // Facts.
    std::vector<std::pair<std::string, std::string>> rows;
    if (info && !info->spectralType.empty()) {
        std::string v = info->spectralType;
        if (const char* col = classColour(cls.spectralClass)) v += std::string("   (class ") + cls.spectralClass + ": " + col + ")";
        if (in.simbad && !in.simbad->spType.empty() && in.simbad->spType != info->spectralType)
            v += "   SIMBAD: " + in.simbad->spType;
        rows.push_back({"Spectral type", v});
    } else if (cls.spectralClass) {
        rows.push_back({"Spectral class", std::string(1, cls.spectralClass) + " (from colour)"});
    }
    if (in.physics) {
        rows.push_back({"Temperature", withCommas(std::llround(teff / 10.0) * 10) + " K"});
        rows.push_back({"Luminosity", sig3(in.physics->luminosityLsun) + " × Sun"});
        rows.push_back({"Radius", sig3(in.physics->radiusRsun) + " × Sun"});
        if (cls.mainSequence && !(rec.flags & data::StarFlag::Sun)) {
            float m = massFromLuminosity(in.physics->luminosityLsun);
            rows.push_back({"Mass (est.)", "~" + sig3(m) + " × Sun"});
            rows.push_back({"Lifetime (est.)", formatYears(10.0 * m / std::max(in.physics->luminosityLsun, 1e-6f)) +
                                                   " on the main sequence"});
        }
    }
    if (in.simbad) {
        const auto& sb = *in.simbad;
        // Measured from spectra (published), as opposed to the estimates above from photometry.
        std::string spec;
        auto add = [&](const std::string& v) { spec += (spec.empty() ? "" : "  ·  ") + v; };
        if (!std::isnan(sb.teffK)) add(withCommas(std::llround(sb.teffK)) + " K");
        if (!std::isnan(sb.logg)) {
            char b[32];
            std::snprintf(b, sizeof b, "log g %.2f", sb.logg);
            add(b);
        }
        if (!std::isnan(sb.feH)) {
            char b[96];
            std::snprintf(b, sizeof b, "[Fe/H] %+.2f (%s× the Sun's iron)", sb.feH, sig3(std::pow(10.0, sb.feH)).c_str());
            add(b);
        }
        if (!spec.empty()) {
            if (sb.feHRef.size() >= 4 && std::isdigit((unsigned char)sb.feHRef[0])) add("published " + sb.feHRef.substr(0, 4));
            rows.push_back({"Spectroscopy", spec});
        }
        if (!std::isnan(sb.rvKms)) {
            char b[64];
            std::snprintf(b, sizeof b, "%+.1f km/s", sb.rvKms);
            rows.push_back({"Radial velocity",
                            std::string(b) + (std::fabs(sb.rvKms) < 0.5f ? "" : sb.rvKms < 0 ? "  (approaching)" : "  (receding)")});
        }
    }
    {
        char b[32];
        std::snprintf(b, sizeof b, "%.2f", rec.absMag);
        rows.push_back({"Absolute mag", b});
        if (info && !std::isnan(info->appMag)) {
            std::snprintf(b, sizeof b, "%.2f", info->appMag);
            rows.push_back({"Apparent mag", std::string(b) + " from Earth"});
        }
    }
    DVec3 pos(double(rec.x), double(rec.y), double(rec.z));
    if (!(rec.flags & data::StarFlag::Sun)) rows.push_back({"Distance", formatDistance(length(pos)) + " from Sol"});
    rows.push_back({"Camera", formatDistance(length(pos - in.eye)) + " away"});
    std::string notes;
    if (rec.flags & data::StarFlag::Variable) notes += "Variable star";
    if (in.simbad && !in.simbad->wds.empty())
        notes += std::string(notes.empty() ? "" : "  ·  ") + "Component " +
                 (in.simbad->wdsComp.empty() ? "?" : in.simbad->wdsComp) + " of a multiple system (see System)";
    else if (rec.flags & data::StarFlag::Multiple)
        notes += std::string(notes.empty() ? "" : "  ·  ") + "Multiple-star system";
    if (!notes.empty()) rows.push_back({"Notes", notes});
    if (in.simbad && in.simbad->nbref > 0)
        rows.push_back({"Literature", withCommas(in.simbad->nbref) + " papers mention it (SIMBAD)"});
    if (!cls.hrPosition.empty()) rows.push_back({"HR position", cls.hrPosition});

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
    y += line * 0.5f;

    // HR diagram.
    put("HR DIAGRAM", xl, kHeading);
    put("brightness against temperature", xl + text.measure("HR DIAGRAM") + 10 * s, kKey);
    rule(y);
    y += line * 0.7f;
    const float axisW = text.measure("-10") + 8 * s;
    // The plot takes what is left above the bottom-right speed readout (~64 pt), 120-230 pt tall.
    const float tail = f.ascent + 4 * s + 2 * line + f.descent + pad;
    const float plotH = std::clamp(float(view.height) - 64 * s - tail - y, 120 * s, 230 * s);
    const float px0 = xl + axisW, px1 = xr, py0 = y, py1 = y + plotH;
    auto toX = [&](float u) { return px0 + u * (px1 - px0); };
    auto toY = [&](float v) { return py0 + v * (py1 - py0); };
    if (out) {
        out->addRect(px0, py0, px1, py1, kPlot);
        const float dot = std::max(1.0f, 1.4f * s);
        for (const auto& p : hrPoints_) {
            float x = toX(p.u), yy = toY(p.v);
            out->addRect(x - dot * 0.5f, yy - dot * 0.5f, x + dot * 0.5f, yy + dot * 0.5f, p.color);
        }
        // Main-sequence reference curve, dotted.
        for (float lt = std::log10(2900.0f); lt <= std::log10(40000.0f); lt += 0.004f) {
            float t = std::pow(10.0f, lt);
            float x = toX(hrU(t)), yy = toY(hrV(mainSequenceAbsMag(t)));
            out->addRect(x - 0.6f * s, yy - 0.6f * s, x + 0.6f * s, yy + 0.6f * s, Rgba8{150, 175, 220, 140});
        }
        auto region = [&](const char* label, float t, float m) {
            float x = toX(hrU(t)), yy = toY(hrV(m));
            out->addText(label, x, yy, kRegion, false);
        };
        region("SUPERGIANTS", 15000, -7.6f);
        region("GIANTS", 3900, -3.6f);
        region("MAIN SEQUENCE", 33000, 3.5f);
        region("WHITE DWARFS", 30000, 13.5f);

        // Axes.
        for (int m = -5; m <= 15; m += 5) {
            char b[8];
            std::snprintf(b, sizeof b, "%d", m);
            float yy = toY(hrV(float(m)));
            out->addText(b, px0 - 6 * s - text.measure(b), yy + f.ascent * 0.35f, kAxis, false);
            out->addRect(px0, yy, px0 + 4 * s, yy + std::max(1.0f, s * 0.75f), kRule);
        }
        for (float t : {30000.0f, 10000.0f, 6000.0f, 3000.0f}) {
            std::string b = withCommas((long long)t) + (t == 3000.0f ? " K" : "");
            float x = toX(hrU(t));
            float tw = text.measure(b);
            out->addRect(x, py1 - 4 * s, x + std::max(1.0f, s * 0.75f), py1, kRule);
            out->addText(b, std::min(x - tw * 0.5f, px1 - tw), py1 + f.ascent + 4 * s, kAxis, false);
        }

        // The selected star.
        if (teff > 0) {
            float u = std::clamp(hrU(teff), 0.0f, 1.0f), v = std::clamp(hrV(rec.absMag), 0.0f, 1.0f);
            float x = toX(u), yy = toY(v);
            float t = std::max(1.0f, s);
            out->addRect(px0, yy - t * 0.5f, px1, yy + t * 0.5f, kCross);
            out->addRect(x - t * 0.5f, py0, x + t * 0.5f, py1, kCross);
            float b = 5 * s;
            out->addRect(x - b, yy - b, x + b, yy - b + t, kHeading);
            out->addRect(x - b, yy + b - t, x + b, yy + b, kHeading);
            out->addRect(x - b, yy - b, x - b + t, yy + b, kHeading);
            out->addRect(x + b - t, yy - b, x + b, yy + b, kHeading);
        }
    }
    y = py1 + f.ascent + 4 * s + line;
    {
        float yAxisNoteY = y;
        if (out) {
            out->addText("absolute magnitude (brighter up)  ·  temperature (hotter left)", xl, yAxisNoteY, kKey, false);
        }
        y += line;
    }
    if (out) out->addText("Click empty space to deselect  ·  C travel there", xl, y, kAxis, false);
    float bottom = y + f.descent + pad;
    return {x0, y0, x0 + w, bottom};
}

}  // namespace sc
