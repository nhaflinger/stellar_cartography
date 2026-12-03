#include "data/StarInfo.h"

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace sc::data {

namespace {

// Splits on tabs into views of line (valid while line lives).
void splitTabs(std::string_view line, std::vector<std::string_view>& out) {
    out.clear();
    size_t start = 0;
    while (true) {
        size_t tab = line.find('\t', start);
        out.push_back(line.substr(start, tab == std::string_view::npos ? std::string_view::npos : tab - start));
        if (tab == std::string_view::npos) break;
        start = tab + 1;
    }
}

template <typename T> T parseOr(std::string_view s, T fallback) {
    if (s.empty()) return fallback;
    T v{};
    auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return r.ec == std::errc{} ? v : fallback;
}

}  // namespace

std::vector<StarInfo> loadStarInfo(const std::string& path) {
    std::ifstream f(path);
    if (!f) return {};
    std::string line;
    std::getline(f, line);
    if (line.rfind("index\thip\thd\tname\tdesignation\tconstellation\tspectral_type\tapp_mag", 0) != 0)
        throw std::runtime_error(path + ": unexpected header");

    std::vector<StarInfo> info;
    std::vector<std::string_view> c;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        splitTabs(line, c);
        if (c.size() < 10) throw std::runtime_error(path + ": malformed line: " + line);
        size_t index = parseOr<size_t>(c[0], info.size());
        if (index != info.size()) throw std::runtime_error(path + ": rows out of order at " + std::string(c[0]));
        StarInfo s;
        s.hip = parseOr<int64_t>(c[1], 0);
        s.hd = parseOr<int64_t>(c[2], 0);
        s.name = c[3];
        s.designation = c[4];
        s.constellation = c[5];
        s.spectralType = c[6];
        s.appMag = parseOr<float>(c[7], NAN);
        s.raDeg = parseOr<double>(c[8], NAN);
        s.decDeg = parseOr<double>(c[9], NAN);
        info.push_back(std::move(s));
    }
    return info;
}

}  // namespace sc::data
