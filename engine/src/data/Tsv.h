#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sc::data {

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

}  // namespace sc::data
