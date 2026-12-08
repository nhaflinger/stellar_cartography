#include "app/Hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace sc {

namespace {

struct Control {
    const char* keys;
    const char* action;
};

struct ControlGroup {
    const char* title;
    std::vector<Control> controls;
};

const std::vector<ControlGroup>& controlGroups() {
    static const std::vector<ControlGroup> groups = {
        {"NAVIGATION",
         {{"Left drag / arrows", "Orbit"},
          {"Right drag, Shift+drag", "Pan"},
          {"Scroll / pinch", "Zoom"},
          {"W  S", "Fly in / out"},
          {"A  D  Q  E", "Pan left / right / down / up"},
          {"1  2  3  4", "Sol / local 300 pc / top-down / Sun close-up"},
          {"Click", "Select a star or nebula: details"},
          {"Double-click  /  C", "Travel there (a nebula: along Earth's line of sight, held on it; a galaxy: the scope)"},
          {"T", "Travel style: reticle zoom-in / plotted route"},
          {"/", "Find a star or nebula by name (* ? wildcards)"}}},
        {"SCOPE",
         {{"O", "Scope up / down: magnify the sky from here"},
          {"Drag / arrows", "Look around"},
          {"Scroll / pinch", "Magnify (up to 2,500×)"}}},
        {"DISPLAY",
         {{"L", "Labels: names / + designations / off"},
          {"G", "Grid: rings, spokes, Sun marker"},
          {"V", "Drop lines to the Galactic plane"},
          {"B", "Bloom (glow)"},
          {"M", "Milky Way glow: photographic / as the eye sees it / off"},
          {"N", "Nebulae (images at their real place)"},
          {"K", "Gaia's stars (points): on / tinted green / off"},
          {"X", "Auto-gain with zoom"},
          {"[  ]", "Star exposure"},
          {"-  =", "Colour saturation"},
          {"F", "Fullscreen"}}},
        {"OTHER",
         {{"H", "Show / hide this help window"},
          {"I", "Status bar"},
          {"P", "Screenshot (to ~/Pictures/Stellar Cartography)"},
          {"R", "Record a movie of the sky: start / stop (to ~/Movies/Stellar Cartography)"},
          {"Shift+R", "Record a movie with the panels and status: start / stop"},
          {"Esc", "Scope down / free a held view / deselect / leave full screen / quit"}}},
    };
    return groups;
}

const Rgba8 kHeading{255, 186, 110, 255};
const Rgba8 kStatus{165, 190, 230, 235};
const Rgba8 kOn{140, 220, 160, 255};
const Rgba8 kOff{150, 150, 165, 255};

std::string withCommas(uint64_t n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return s;
}

// Distance in the most readable unit: pc (+ly), AU, or km.
std::string formatDistance(double pc) {
    char b[64];
    double au = pc * 206264.806;
    if (pc >= 0.05) std::snprintf(b, sizeof b, "%.3g pc (%.3g ly)", pc, pc * 3.261563777);
    else if (au >= 0.05) std::snprintf(b, sizeof b, "%.3g AU", au);
    else {
        double km = au * 1.495978707e8;
        if (km < 10000) std::snprintf(b, sizeof b, "%.3g km", km);
        else {  // three significant figures with thousands separators: "7,070,000 km"
            double p = std::pow(10.0, std::floor(std::log10(km)) - 2);
            return withCommas(uint64_t(std::llround(std::round(km / p) * p))) + " km";
        }
    }
    return b;
}

// Speed: km/s below a tenth of light speed, then multiples of c.
std::string formatSpeed(double pcPerSec) {
    constexpr double kKmPerPc = 3.0856775814913673e13, kC = 299792.458;
    double kms = pcPerSec * kKmPerPc, c = kms / kC;
    char b[64];
    if (c < 0.1) {
        if (kms < 100) std::snprintf(b, sizeof b, "%.3g km/s", kms);
        else {
            double p = std::pow(10.0, std::floor(std::log10(kms)) - 2);
            return withCommas(uint64_t(std::llround(std::round(kms / p) * p))) + " km/s";
        }
    } else if (c < 10) std::snprintf(b, sizeof b, "%.2f c", c);
    else if (c < 1000) std::snprintf(b, sizeof b, "%.0f c", c);
    else {  // scientific: "1.23 × 10⁸ c"
        int e = int(std::floor(std::log10(c)));
        double m = c / std::pow(10.0, e);
        if (m >= 9.995) m /= 10, ++e;
        static const char* kSup[] = {"⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹"};
        std::snprintf(b, sizeof b, "%.2f × 10", m);
        std::string out = b;
        for (char d : std::to_string(e)) out += kSup[d - '0'];
        return out + " c";
    }
    return b;
}

// Speed readout, bottom right, while flying a route.
ScreenRect drawSpeed(TextRenderer* out, const TextRenderer& text, const View& view, const HudState& st) {
    const FontAtlas& f = text.font();
    const float s = view.pixelScale;
    const float pad = 10 * s;
    const std::string label = "SPEED ", value = formatSpeed(st.speedPcPerSec);
    // Fixed width (for a wide value) so the panel does not jitter as digits change.
    float w = text.measure(label) + std::max(text.measure(value), text.measure("88,888,888 km/s")) + pad * 2;
    float x1 = float(view.width) - 24 * s, yBottom = float(view.height) - 20 * s;
    float y = yBottom - pad - f.descent;
    ScreenRect rect{x1 - w, y - f.ascent - pad, x1, yBottom};
    if (!out) return rect;
    out->addRect(rect.x0, rect.y0, rect.x1, rect.y1, {6, 12, 26, 190});
    out->addRect(rect.x0, rect.y0, rect.x0 + 3 * s, rect.y1, kHeading);  // accent bar
    out->addText(label, rect.x0 + pad, y, kStatus, false);
    out->addText(value, rect.x0 + pad + text.measure(label), y, kHeading, false);
    return rect;
}

// Top left: the recording's light and time while a movie records, and a brief note below it.
ScreenRect drawRecording(TextRenderer* out, const TextRenderer& text, const View& view, const HudState& st) {
    const FontAtlas& f = text.font();
    const float s = view.pixelScale;
    const float pad = 10 * s, x0 = 24 * s, y0 = 20 * s;
    float y = y0 + pad + f.ascent, x1 = x0;
    if (st.recordingSeconds >= 0) {
        const int t = int(st.recordingSeconds);
        char label[48];
        std::snprintf(label, sizeof label, "REC  %d:%02d%s", t / 60, t % 60, st.recordingOverlays ? "  with panels" : "");
        const float dot = f.ascent * 0.6f;
        const float w = pad + dot + 8 * s + text.measure(label) + pad;
        x1 = x0 + w;
        if (out) {
            out->addRect(x0, y0, x1, y + f.descent + pad, {6, 12, 26, 190});
            // The light blinks once a second, as a camera's does.
            const uint8_t a = std::fmod(st.recordingSeconds, 1.0) < 0.6 ? 255 : 90;
            const float cy = y - f.ascent * 0.35f;
            out->addRect(x0 + pad, cy - dot * 0.5f, x0 + pad + dot, cy + dot * 0.5f, {235, 60, 50, a});
            out->addText(label, x0 + pad + dot + 8 * s, y, {240, 236, 230, 255}, false);
        }
        y += f.descent + pad + 6 * s + f.ascent;
    }
    if (!st.notice.empty() && st.noticeOpacity > 0) {
        const float w = text.measure(st.notice);
        x1 = std::max(x1, x0 + w);
        if (out) out->addText(st.notice, x0, y, {kStatus.r, kStatus.g, kStatus.b, uint8_t(kStatus.a * st.noticeOpacity)});
        y += f.descent;
    }
    return x1 > x0 ? ScreenRect{x0, y0, x1, y} : ScreenRect{};
}

ScreenRect drawStatus(TextRenderer* out, const TextRenderer& text, const View& view, const HudState& st) {
    const FontAtlas& f = text.font();
    const float s = view.pixelScale;
    const float line = std::round(f.lineHeight * 1.2f);
    const float pad = 10 * s;

    // Line 1: layer toggles, each "NAME value" with the value coloured by state.
    struct Item {
        std::string name, value;
        bool on;
    };
    char exp[64], sat[32];
    std::snprintf(exp, sizeof exp, "%.2f", st.exposure);
    if (st.exposureBoost > 1.05f)
        std::snprintf(exp, sizeof exp, "%.2f  ×%.0f for the nebula", st.exposure, st.exposureBoost);
    std::snprintf(sat, sizeof sat, "%.1f", st.saturation);
    std::vector<Item> items = {
        {"LABELS", toString(st.labels), st.labels != LabelMode::Off},
        {"GRID", st.grid ? "on" : "off", st.grid},
        {"DROP LINES", st.dropLines ? "on" : "off", st.dropLines && st.grid},
        {"BLOOM", st.bloom ? "on" : "off", st.bloom},
        {"AUTO-GAIN", st.autoGain ? "on" : "off", st.autoGain},
        {"EXPOSURE", exp, true},
        {"SATURATION", sat, true},
        {"TRAVEL", st.reticleTravel ? "reticle" : "route", true},
    };
    if (st.nebulae >= 0) items.insert(items.begin() + 4, {"NEBULAE", st.nebulae ? "on" : "off", st.nebulae == 1});
    if (st.gaia >= 0) items.insert(items.begin() + 4, {"GAIA", st.gaia == 2 ? "green" : st.gaia == 1 ? "on" : "off", st.gaia > 0});
    if (st.skyDome >= 0) items.insert(items.begin() + 4, {"MILKY WAY", st.skyDome == 2 ? "photo" : st.skyDome == 1 ? "eye" : "off", st.skyDome > 0});

    // Line 2: scene readout.
    char where[256];
    char rate[48];
    if (st.refreshHz > 0) std::snprintf(rate, sizeof rate, "%.0f fps (%.0f Hz display)", st.fps, st.refreshHz);
    else std::snprintf(rate, sizeof rate, "%.0f fps", st.fps);
    char drawn[48] = "";
    if (st.starsDrawn > 0) std::snprintf(drawn, sizeof drawn, " (%.1f M drawn)", double(st.starsDrawn) / 1e6);
    std::snprintf(where, sizeof where, "%s stars%s  ·  %s  ·  %s from target  ·  target (%.1f, %.1f, %.1f) pc  ·  H help",
                  withCommas(st.starCount).c_str(), drawn, rate, formatDistance(st.zoomDistancePc).c_str(), st.target.x,
                  st.target.y, st.target.z);

    float x = 24 * s;
    float yBottom = float(view.height) - 20 * s;
    float y2 = yBottom - pad - f.descent;   // baseline of line 2
    float y1 = y2 - line;                   // baseline of line 1

    float w1 = 0;
    const float sep = 18 * s;
    for (const auto& it : items) w1 += text.measure(it.name + " ") + text.measure(it.value) + sep;
    float w = std::max(w1, text.measure(where)) + pad * 2;
    ScreenRect rect{x - pad, y1 - f.ascent - pad, x - pad + w, yBottom};
    if (!out) return rect;
    out->addRect(rect.x0, rect.y0, rect.x1, rect.y1, {6, 12, 26, 190});

    float px = x;
    for (const auto& it : items) {
        std::string name = it.name + " ";
        out->addText(name, px, y1, kStatus, false);
        px += text.measure(name);
        out->addText(it.value, px, y1, it.on ? kOn : kOff, false);
        px += text.measure(it.value) + sep;
    }
    out->addText(where, x, y2, kStatus, false);
    return rect;
}

}  // namespace

std::vector<uint32_t> hudCodepoints() {
    return {0x00D7, 0x2070, 0x00B9, 0x00B2, 0x00B3, 0x2074, 0x2075, 0x2076, 0x2077, 0x2078, 0x2079};
}

std::vector<platform::HelpSection> helpSections() {
    std::vector<platform::HelpSection> out;
    for (const auto& g : controlGroups()) {
        platform::HelpSection sec{g.title, {}};
        for (const auto& c : g.controls) sec.rows.emplace_back(c.keys, c.action);
        out.push_back(std::move(sec));
    }
    return out;
}

void printControls() {
    for (const auto& g : controlGroups()) {
        std::printf("%s\n", g.title);
        for (const auto& c : g.controls) std::printf("  %-24s %s\n", c.keys, c.action);
    }
}

std::vector<ScreenRect> hudRegions(const TextRenderer& text, const View& view, const HudState& state) {
    std::vector<ScreenRect> r;
    if (state.showStatus) r.push_back(drawStatus(nullptr, text, view, state));
    if (state.speedPcPerSec > 0) r.push_back(drawSpeed(nullptr, text, view, state));
    if (ScreenRect rec = drawRecording(nullptr, text, view, state); rec.x1 > rec.x0) r.push_back(rec);
    return r;
}

void drawHud(TextRenderer& text, const View& view, const HudState& state) {
    if (state.showStatus) drawStatus(&text, text, view, state);
    if (state.speedPcPerSec > 0) drawSpeed(&text, text, view, state);
}

void drawRecordingIndicator(TextRenderer& text, const View& view, const HudState& state) {
    drawRecording(&text, text, view, state);
}

}  // namespace sc
