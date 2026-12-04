#include "app/StarSearch.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "app/StarDetails.h"

namespace sc {

namespace {

// ASCII lower-case; other bytes (UTF-8 Greek etc.) unchanged.
std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// "α¹ Cen" -> "alpha1 cen": Greek letters spelled out, superscript digits made plain.
std::string transliterate(const std::string& s) {
    static const std::pair<const char*, const char*> kMap[] = {
        {"α", "alpha"}, {"β", "beta"},   {"γ", "gamma"},   {"δ", "delta"}, {"ε", "epsilon"}, {"ζ", "zeta"},
        {"η", "eta"},   {"θ", "theta"},  {"ι", "iota"},    {"κ", "kappa"}, {"λ", "lambda"},  {"μ", "mu"},
        {"ν", "nu"},    {"ξ", "xi"},     {"ο", "omicron"}, {"π", "pi"},    {"ρ", "rho"},     {"σ", "sigma"},
        {"τ", "tau"},   {"υ", "upsilon"}, {"φ", "phi"},    {"χ", "chi"},   {"ψ", "psi"},     {"ω", "omega"},
        {"¹", "1"},     {"²", "2"},      {"³", "3"},       {"⁴", "4"},     {"⁵", "5"},       {"⁶", "6"},
        {"⁷", "7"},     {"⁸", "8"},      {"⁹", "9"},       {"⁰", "0"},
    };
    std::string out;
    for (size_t i = 0; i < s.size();) {
        bool done = false;
        for (const auto& [from, to] : kMap) {
            size_t n = std::char_traits<char>::length(from);
            if (s.compare(i, n, from) == 0) {
                out += to;
                i += n;
                done = true;
                break;
            }
        }
        if (!done) out += s[i++];
    }
    return out;
}

}  // namespace

StarSearch::StarSearch(const data::StarCatalog& catalog, const std::vector<data::StarInfo>& info) {
    entries_.reserve(info.size());
    for (uint32_t i = 0; i < info.size() && i < catalog.stars.size(); ++i) {
        const auto& s = info[i];
        Entry e{i, {}, {}, !s.name.empty(), std::isnan(s.appMag) ? 99.0f : s.appMag};
        auto add = [&](std::string key, uint8_t tier) {
            if (key.empty() || std::find(e.keys.begin(), e.keys.end(), key) != e.keys.end()) return;
            e.keys.push_back(std::move(key));
            e.tier.push_back(tier);
        };
        add(lower(s.name), 0);
        add(lower(s.alias), 0);
        if (!s.designation.empty()) {
            add(lower(s.designation), 1);
            // "α¹ Cen" also as "alpha1 cen" and "alpha cen" (component digit dropped).
            std::string t = lower(transliterate(s.designation));
            add(t, 1);
            std::string plain;
            for (size_t k = 0; k < t.size(); ++k)
                if (!(std::isdigit(static_cast<unsigned char>(t[k])) && k > 0 && std::isalpha(static_cast<unsigned char>(t[k - 1]))))
                    plain += t[k];
            add(plain, 1);
        }
        if (s.hip) add("hip " + std::to_string(s.hip), 1);
        if (s.hd) add("hd " + std::to_string(s.hd), 1);
        if (!s.constellation.empty()) add(lower(constellationName(s.constellation)), 2);
        if (catalog.stars[i].flags & data::StarFlag::Sun) add("sun", 0), e.named = true, e.appMag = -27.0f;
        if (!e.keys.empty()) entries_.push_back(std::move(e));
    }
}

bool StarSearch::globMatch(const std::string& p, const std::string& t) {
    // Iterative wildcard match: on a mismatch, back up to the last * and let it take one more
    // character. Linear in practice.
    size_t pi = 0, ti = 0, star = std::string::npos, mark = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi, ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++, mark = ti;
        } else if (star != std::string::npos) {
            pi = star + 1, ti = ++mark;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

std::vector<uint32_t> StarSearch::find(const std::string& pattern, size_t limit, size_t* total) const {
    std::string p = lower(pattern);
    // Trim spaces.
    p.erase(0, p.find_first_not_of(' '));
    p.erase(p.find_last_not_of(' ') + 1);
    if (total) *total = 0;
    if (p.empty()) return {};
    if (p.find_first_of("*?") == std::string::npos) p = "*" + p + "*";

    struct Hit {
        const Entry* e;
        uint8_t tier;  // best (lowest) tier of the keys that matched
    };
    std::vector<Hit> hits;
    for (const Entry& e : entries_) {
        uint8_t best = 255;
        for (size_t k = 0; k < e.keys.size(); ++k)
            if (e.tier[k] < best && globMatch(p, e.keys[k])) best = e.tier[k];
        if (best != 255) hits.push_back({&e, best});
    }
    if (total) *total = hits.size();
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.tier != b.tier) return a.tier < b.tier;
        if (a.e->named != b.e->named) return a.e->named;
        return a.e->appMag < b.e->appMag;
    });
    std::vector<uint32_t> out;
    for (size_t i = 0; i < hits.size() && i < limit; ++i) out.push_back(hits[i].e->index);
    return out;
}

}  // namespace sc
