#include "app/PanelFormat.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace sc {

float massFromLuminosity(float L) {
    if (L < 0.033f) return std::pow(L / 0.23f, 1.0f / 2.3f);
    if (L < 16.0f) return std::pow(L, 0.25f);
    if (L < 1.4f * std::pow(55.0f, 3.5f)) return std::pow(L / 1.4f, 1.0f / 3.5f);
    return L / 32000.0f;
}

std::string withCommas(long long n) {
    std::string s = std::to_string(std::llabs(n));
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return n < 0 ? "-" + s : s;
}

// Three significant figures, without exponents in the everyday range.
std::string sig3(double x) {
    char b[48];
    double a = std::fabs(x);
    if (a >= 1000) {
        double p = std::pow(10.0, std::floor(std::log10(a)) - 2);
        return withCommas((long long)std::llround(std::round(x / p) * p));
    }
    if (a >= 100) std::snprintf(b, sizeof b, "%.0f", x);
    else if (a >= 10) std::snprintf(b, sizeof b, "%.1f", x);
    else if (a >= 0.01 || a == 0) std::snprintf(b, sizeof b, "%.3g", x);
    else std::snprintf(b, sizeof b, "%.2e", x);
    return b;
}

std::string formatDistance(double pc) {
    char b[80];
    double au = pc * 206264.806;
    if (pc >= 0.05) std::snprintf(b, sizeof b, "%s pc  ·  %s ly", sig3(pc).c_str(), sig3(pc * 3.261563777).c_str());
    else if (au >= 0.05) std::snprintf(b, sizeof b, "%s AU", sig3(au).c_str());
    else std::snprintf(b, sizeof b, "%s km", sig3(au * 1.495978707e8).c_str());
    return b;
}

std::string formatYears(double gyr) {
    char b[48];
    if (gyr >= 1) std::snprintf(b, sizeof b, "~%s billion years", sig3(gyr > 10 ? std::round(gyr) : gyr).c_str());
    else std::snprintf(b, sizeof b, "~%s million years", sig3(gyr * 1000).c_str());
    return b;
}

std::vector<std::string> wrap(const TextRenderer& text, const std::string& s, float maxWidth) {
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0;
    while (i < s.size()) {
        size_t sp = s.find(' ', i);
        std::string word = s.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
        i = sp == std::string::npos ? s.size() : sp + 1;
        std::string trial = cur.empty() ? word : cur + " " + word;
        if (!cur.empty() && text.measure(trial) > maxWidth) {
            lines.push_back(cur);
            cur = word;
        } else {
            cur = trial;
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

std::vector<std::string> wrapItems(const TextRenderer& text, const std::string& s, float maxWidth,
                                   const std::string& sep) {
    std::vector<std::string> lines;
    std::string cur;
    size_t i = 0;
    while (i <= s.size()) {
        size_t at = s.find(sep, i);
        std::string item = s.substr(i, at == std::string::npos ? std::string::npos : at - i);
        i = at == std::string::npos ? s.size() + 1 : at + sep.size();
        if (item.empty()) continue;
        std::string trial = cur.empty() ? item : cur + sep + item;
        if (text.measure(trial) <= maxWidth) {
            cur = trial;
            continue;
        }
        if (!cur.empty()) lines.push_back(cur);
        cur.clear();
        if (text.measure(item) <= maxWidth) {
            cur = item;
        } else {  // one item wider than the line: word-wrap it alone
            auto parts = wrap(text, item, maxWidth);
            for (size_t k = 0; k + 1 < parts.size(); ++k) lines.push_back(parts[k]);
            if (!parts.empty()) cur = parts.back();
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

void fillAnnulus(TextRenderer& t, float cx, float cy, float ri, float ro, Rgba8 c) {
    for (float dy = -ro + 0.5f; dy < ro; dy += 1.0f) {
        float wo = std::sqrt(std::max(ro * ro - dy * dy, 0.0f));
        float wi = std::fabs(dy) < ri ? std::sqrt(ri * ri - dy * dy) : 0.0f;
        if (wi > 0) {
            t.addRect(cx - wo, cy + dy - 0.5f, cx - wi, cy + dy + 0.5f, c);
            t.addRect(cx + wi, cy + dy - 0.5f, cx + wo, cy + dy + 0.5f, c);
        } else {
            t.addRect(cx - wo, cy + dy - 0.5f, cx + wo, cy + dy + 0.5f, c);
        }
    }
}

void strokeArc(TextRenderer& t, float cx, float cy, float r, float a0, float a1, float th, Rgba8 c) {
    // Overlapping squares every half thickness along the arc.
    int n = std::max(2, int(std::ceil(std::fabs(a1 - a0) * r / std::max(0.5f, th * 0.5f))));
    for (int i = 0; i <= n; ++i) {
        float a = a0 + (a1 - a0) * float(i) / float(n);
        float x = cx + r * std::cos(a), y = cy + r * std::sin(a);
        t.addRect(x - th * 0.5f, y - th * 0.5f, x + th * 0.5f, y + th * 0.5f, c);
    }
}

// ---- colours (match the HUD) ---------------------------------------------------------------

}  // namespace sc
