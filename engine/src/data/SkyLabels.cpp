#include "data/SkyLabels.h"

#include "data/SolarSystem.h"
#include "data/Tsv.h"

namespace sc::data {

bool SkyLabels::load(const std::string& buildDir) {
    all_.clear();
    Tsv t(buildDir + "sky_labels.tsv");
    if (!t.ok()) return false;
    constexpr double kDeg = kPi / 180.0;
    while (t.next()) {
        SkyFeature f;
        f.name = t.str("name");
        f.kind = t.str("kind");
        const double a = t.num("ra_deg") * kDeg, d = t.num("dec_deg") * kDeg;
        f.direction = normalize(kIcrsToGalactic * DVec3{std::cos(d) * std::cos(a), std::cos(d) * std::sin(a), std::sin(d)});
        f.sizeDeg = t.num("size_deg");
        f.always = t.num("always") != 0;
        if (!f.name.empty() && std::isfinite(f.sizeDeg)) all_.push_back(std::move(f));
    }
    return !all_.empty();
}

}  // namespace sc::data
