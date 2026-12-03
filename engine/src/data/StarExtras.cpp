#include "data/StarExtras.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string_view>

namespace sc::data {

namespace {

// A TSV file read by column name. Empty field = null.
class Tsv {
public:
    explicit Tsv(const std::string& path) : f_(path) {
        std::string header;
        if (!f_ || !std::getline(f_, header)) return;
        split(header, cols_);
        for (size_t i = 0; i < cols_.size(); ++i) names_.emplace(std::string(cols_[i]), i);
        headerLine_ = std::move(header);
        ok_ = true;
    }
    bool ok() const { return ok_; }
    bool next() {
        while (std::getline(f_, line_)) {
            if (line_.empty()) continue;
            split(line_, row_);
            return true;
        }
        return false;
    }
    std::string_view get(const char* col) const {
        auto it = names_.find(col);
        return it == names_.end() || it->second >= row_.size() ? std::string_view{} : row_[it->second];
    }
    std::string str(const char* col) const { return std::string(get(col)); }
    double num(const char* col) const {
        std::string_view s = get(col);
        if (s.empty()) return NAN;
        // from_chars for double is fine on current Apple clang; strtod handles any exponent form.
        std::string tmp(s);
        char* end = nullptr;
        double v = std::strtod(tmp.c_str(), &end);
        return end == tmp.c_str() ? NAN : v;
    }
    int64_t integer(const char* col, int64_t fallback) const {
        double v = num(col);
        return std::isnan(v) ? fallback : int64_t(std::llround(v));
    }

private:
    static void split(std::string_view line, std::vector<std::string_view>& out) {
        out.clear();
        size_t start = 0;
        while (true) {
            size_t tab = line.find('\t', start);
            out.push_back(line.substr(start, tab == std::string_view::npos ? std::string_view::npos : tab - start));
            if (tab == std::string_view::npos) break;
            start = tab + 1;
        }
    }

    std::ifstream f_;
    std::string headerLine_, line_;
    std::vector<std::string_view> cols_, row_;
    std::unordered_map<std::string, size_t> names_;
    bool ok_ = false;
};

std::vector<std::string> splitBars(std::string_view s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size() && !s.empty()) {
        size_t bar = s.find('|', start);
        std::string_view part = s.substr(start, bar == std::string_view::npos ? std::string_view::npos : bar - start);
        if (!part.empty()) out.emplace_back(part);
        if (bar == std::string_view::npos) break;
        start = bar + 1;
    }
    return out;
}

}  // namespace

void StarExtras::load(const std::string& dir, size_t recordCount) {
    const std::string base = dir.empty() || dir.back() == '/' ? dir : dir + "/";

    if (Tsv t(base + "stars.simbad.tsv"); t.ok()) {
        while (t.next()) {
            int64_t i = t.integer("index", -1);
            if (i < 0 || size_t(i) >= recordCount) continue;
            SimbadInfo s;
            s.id = t.str("simbad_id");
            s.otype = t.str("otype");
            s.otypeLabel = t.str("otype_label");
            s.spType = t.str("sp_type");
            s.rvKms = float(t.num("rv_kms"));
            s.nbref = int(t.integer("nbref", 0));
            s.teffK = float(t.num("teff_k"));
            s.logg = float(t.num("logg"));
            s.feH = float(t.num("fe_h"));
            s.feHRef = t.str("fe_h_ref");
            s.gaiaDr3 = t.str("gaia_dr3");
            s.wds = t.str("wds");
            s.wdsComp = t.str("wds_comp");
            s.names = splitBars(t.get("names"));
            s.aliases = splitBars(t.get("aliases"));
            if (!s.wds.empty()) membersByWds_.emplace(s.wds, uint32_t(i));
            simbad_.emplace(uint32_t(i), std::move(s));
        }
    }

    if (Tsv t(base + "planets.tsv"); t.ok()) {
        while (t.next()) {
            Planet p;
            p.hostIndex = t.integer("index", -1);
            if (p.hostIndex >= int64_t(recordCount)) p.hostIndex = -1;
            p.name = t.str("planet");
            p.host = t.str("host");
            p.kind = t.str("kind");
            p.status = t.str("status");
            p.catalog = t.str("catalog");
            p.method = t.str("discovery_method");
            p.facility = t.str("disc_facility");
            p.discYear = int(t.integer("disc_year", 0));
            p.periodD = t.num("period_d");
            p.aAu = t.num("a_au");
            p.ecc = t.num("ecc");
            p.inclDeg = t.num("incl_deg");
            p.radiusEarth = t.num("radius_earth");
            p.massEarth = t.num("mass_earth");
            p.massKind = t.str("mass_kind");
            p.eqTempK = t.num("eq_temp_k");
            p.insolEarth = t.num("insol_earth");
            p.hostTeffK = t.num("host_teff_k");
            p.hostMassMsun = t.num("host_mass_msun");
            p.hostRadiusRsun = t.num("host_radius_rsun");
            p.hostX = t.num("host_x_pc");
            p.hostY = t.num("host_y_pc");
            p.hostZ = t.num("host_z_pc");
            p.hostDistPc = t.num("host_dist_pc");
            if (p.hostIndex >= 0) planetsByHost_.emplace(uint32_t(p.hostIndex), planets_.size());
            planets_.push_back(std::move(p));
        }
    }

    if (Tsv t(base + "doubles.tsv"); t.ok()) {
        while (t.next()) {
            int64_t i = t.integer("index", -1);
            if (i < 0 || size_t(i) >= recordCount) continue;
            DoublePair d;
            d.wds = t.str("wds");
            d.selfComp = t.str("self_comp");
            d.discoverer = t.str("discoverer");
            d.pair = t.str("pair");
            d.lastObs = int(t.integer("last_obs", 0));
            d.nobs = int(t.integer("nobs", 0));
            d.sepArcsec = t.num("sep_arcsec");
            d.sepAu = t.num("sep_au");
            d.paDeg = t.num("pa_deg");
            d.mag1 = t.num("mag1");
            d.mag2 = t.num("mag2");
            d.optical = t.integer("optical", 0) != 0;
            d.periodYr = t.num("period_yr");
            d.aArcsec = t.num("a_arcsec");
            d.aAu = t.num("a_au");
            d.ecc = t.num("ecc");
            d.inclDeg = t.num("incl_deg");
            d.orbitGrade = int(t.integer("orbit_grade", 0));
            pairsByRecord_.emplace(uint32_t(i), pairs_.size());
            pairs_.push_back(std::move(d));
        }
    }
    std::printf("star extras: %zu SIMBAD, %zu planets, %zu double-star pairs\n", simbad_.size(), planets_.size(),
                pairs_.size());
}

const SimbadInfo* StarExtras::simbad(uint32_t index) const {
    auto it = simbad_.find(index);
    return it == simbad_.end() ? nullptr : &it->second;
}

std::vector<const Planet*> StarExtras::planetsOf(uint32_t index) const {
    std::vector<const Planet*> out;
    auto [a, b] = planetsByHost_.equal_range(index);
    for (auto it = a; it != b; ++it) out.push_back(&planets_[it->second]);
    std::sort(out.begin(), out.end(), [](const Planet* x, const Planet* y) {
        double px = std::isnan(x->periodD) ? 1e30 : x->periodD, py = std::isnan(y->periodD) ? 1e30 : y->periodD;
        return px != py ? px < py : x->name < y->name;
    });
    return out;
}

std::vector<const DoublePair*> StarExtras::pairsOf(uint32_t index) const {
    std::vector<const DoublePair*> out;
    auto [a, b] = pairsByRecord_.equal_range(index);
    for (auto it = a; it != b; ++it) out.push_back(&pairs_[it->second]);
    std::sort(out.begin(), out.end(), [](const DoublePair* x, const DoublePair* y) {
        double sx = std::isnan(x->sepArcsec) ? 1e30 : x->sepArcsec, sy = std::isnan(y->sepArcsec) ? 1e30 : y->sepArcsec;
        return sx < sy;
    });
    return out;
}

std::vector<std::pair<uint32_t, std::string>> StarExtras::systemMembers(const std::string& wds) const {
    std::vector<std::pair<uint32_t, std::string>> out;
    auto [a, b] = membersByWds_.equal_range(wds);
    for (auto it = a; it != b; ++it) {
        const SimbadInfo* s = simbad(it->second);
        out.emplace_back(it->second, s ? s->wdsComp : std::string());
    }
    std::sort(out.begin(), out.end(), [](const auto& x, const auto& y) { return x.second < y.second; });
    return out;
}

}  // namespace sc::data
