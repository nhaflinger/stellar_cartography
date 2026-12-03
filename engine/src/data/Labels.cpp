#include "data/Labels.h"

#include <fstream>
#include <stdexcept>

namespace sc::data {

namespace {
std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t tab = line.find('\t', start);
        out.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
        if (tab == std::string::npos) break;
        start = tab + 1;
    }
    return out;
}

float toFloat(const std::string& s) { return s.empty() ? 0.0f : std::stof(s); }
}  // namespace

std::vector<StarLabel> loadLabels(const std::string& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open labels file: " + path);
    std::string line;
    std::getline(f, line);
    if (line.rfind("index\tname\tdesignation", 0) != 0) throw std::runtime_error(path + ": unexpected header");

    std::vector<StarLabel> labels;
    while (std::getline(f, line)) {
        if (line.empty()) continue;
        auto c = splitTabs(line);
        if (c.size() < 7) throw std::runtime_error(path + ": malformed line: " + line);
        StarLabel l;
        l.index = static_cast<uint32_t>(std::stoul(c[0]));
        l.name = c[1];
        l.designation = c[2];
        l.constellation = c[3];
        l.spectralType = c[4];
        l.distPc = toFloat(c[5]);
        l.appMag = toFloat(c[6]);
        labels.push_back(std::move(l));
    }
    return labels;
}

}  // namespace sc::data
