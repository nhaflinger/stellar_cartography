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
          {"Click", "Select a star: details and HR diagram"},
          {"Double-click  /  C", "Fly to the star"}}},
        {"DISPLAY",
         {{"L", "Labels: names / + designations / off"},
          {"G", "Grid: rings, spokes, Sun marker"},
          {"V", "Drop lines to the Galactic plane"},
          {"B", "Bloom (glow)"},
          {"X", "Auto-gain with zoom"},
          {"[  ]", "Star exposure"},
          {"-  =", "Colour saturation"},
          {"F", "Fullscreen"}}},
        {"OTHER",
         {{"H", "This help"},
          {"I", "Status bar"},
          {"P", "Screenshot"},
          {"Esc", "Deselect / leave full screen / quit"}}},
    };
    return groups;
}

const Rgba8 kPanel{6, 12, 26, 236};
const Rgba8 kRule{70, 110, 180, 160};
const Rgba8 kHeading{255, 186, 110, 255};
const Rgba8 kKey{255, 205, 140, 255};
const Rgba8 kAction{205, 220, 245, 255};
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

ScreenRect drawHelp(TextRenderer* out, const TextRenderer& text, const View& view) {
    const FontAtlas& f = text.font();
    const float s = view.pixelScale;
    const float line = std::round(f.lineHeight * 1.25f);
    const float pad = 16 * s, gap = 24 * s;

    float keyW = 0, actW = 0;
    int rows = 0;
    for (const auto& g : controlGroups()) {
        actW = std::max(actW, text.measure(g.title));
        for (const auto& c : g.controls) {
            keyW = std::max(keyW, text.measure(c.keys));
            actW = std::max(actW, text.measure(c.action));
        }
        rows += int(g.controls.size()) + 2;  // heading + spacer
    }
    float x0 = 24 * s, y0 = 24 * s;
    float w = pad * 2 + keyW + gap + actW;
    float h = pad * 2 + line * float(rows - 1);
    ScreenRect rect{x0, y0, x0 + w, y0 + h};
    if (!out) return rect;
    out->addRect(x0, y0, x0 + w, y0 + h, kPanel);
    out->addRect(x0, y0, x0 + 3 * s, y0 + h, kHeading);  // accent bar

    float y = y0 + pad + f.ascent;
    for (const auto& g : controlGroups()) {
        out->addText(g.title, x0 + pad, y, kHeading, false);
        out->addRect(x0 + pad, y + f.descent + 2 * s, x0 + w - pad, y + f.descent + 2 * s + std::max(1.0f, s), kRule);
        y += line;
        for (const auto& c : g.controls) {
            out->addText(c.keys, x0 + pad, y, kKey, false);
            out->addText(c.action, x0 + pad + keyW + gap, y, kAction, false);
            y += line;
        }
        y += line;
    }
    return rect;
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
    char exp[32], sat[32];
    std::snprintf(exp, sizeof exp, "%.2f", st.exposure);
    std::snprintf(sat, sizeof sat, "%.1f", st.saturation);
    std::vector<Item> items = {
        {"LABELS", toString(st.labels), st.labels != LabelMode::Off},
        {"GRID", st.grid ? "on" : "off", st.grid},
        {"DROP LINES", st.dropLines ? "on" : "off", st.dropLines && st.grid},
        {"BLOOM", st.bloom ? "on" : "off", st.bloom},
        {"AUTO-GAIN", st.autoGain ? "on" : "off", st.autoGain},
        {"EXPOSURE", exp, true},
        {"SATURATION", sat, true},
    };

    // Line 2: scene readout.
    char where[256];
    std::snprintf(where, sizeof where, "%s stars  ·  %.0f fps  ·  %s from target  ·  target (%.1f, %.1f, %.1f) pc  ·  H help",
                  withCommas(st.starCount).c_str(), st.fps, formatDistance(st.zoomDistancePc).c_str(), st.target.x,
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

void printControls() {
    for (const auto& g : controlGroups()) {
        std::printf("%s\n", g.title);
        for (const auto& c : g.controls) std::printf("  %-24s %s\n", c.keys, c.action);
    }
}

std::vector<ScreenRect> hudRegions(const TextRenderer& text, const View& view, const HudState& state) {
    std::vector<ScreenRect> r;
    if (state.showHelp) r.push_back(drawHelp(nullptr, text, view));
    if (state.showStatus) r.push_back(drawStatus(nullptr, text, view, state));
    return r;
}

void drawHud(TextRenderer& text, const View& view, const HudState& state) {
    if (state.showHelp) drawHelp(&text, text, view);
    if (state.showStatus) drawStatus(&text, text, view, state);
}

}  // namespace sc
