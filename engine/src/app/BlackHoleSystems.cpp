#include "app/BlackHoleSystems.h"

#include <algorithm>
#include <cmath>

#include "data/SolarSystem.h"

namespace sc {

void BlackHoleSystems::attach(const data::BlackHoles& holes, data::StarCatalog& catalog,
                              std::vector<data::StarInfo>& info, double jd) {
    holes_ = &holes;
    if (info.size() != catalog.stars.size()) info.resize(catalog.stars.size());
    first_ = uint32_t(catalog.stars.size());
    for (size_t k = 0; k < holes.all().size(); ++k) {
        const data::BlackHole& h = holes.all()[k];
        data::StarRecord r{};
        r.absMag = 99.0f;  // dark: no point
        r.r = r.g = r.b = 0;
        r.flags = data::StarFlag::BlackHole | data::StarFlag::Named;
        holeRecord_.push_back(uint32_t(catalog.stars.size()));
        catalog.stars.push_back(r);
        if (!catalog.physics.empty()) catalog.physics.push_back({0.0f, 0.0f, 0.0f, 0.0f});
        owner_.push_back(int(k));
        companion_.push_back(0);
        data::StarInfo si;
        si.name = h.name;
        si.designation = h.aliases.substr(0, h.aliases.find(','));
        si.alias = h.aliases;
        si.spectralType = "Black hole";
        si.raDeg = h.raDeg;
        si.decDeg = h.decDeg;
        info.push_back(std::move(si));
        if (!h.hasCompanion()) continue;
        data::StarRecord c{};
        c.absMag = h.companionAbsMag;
        c.r = h.companionRgb[0], c.g = h.companionRgb[1], c.b = h.companionRgb[2];
        catalog.stars.push_back(c);
        if (!catalog.physics.empty()) {
            const float rad = std::isfinite(h.companionRadiusRsun) ? h.companionRadiusRsun : 1.0f;
            const float teff = std::isfinite(h.companionTeff) ? h.companionTeff : 5772.0f;
            catalog.physics.push_back({teff, rad, rad * rad * std::pow(teff / 5772.0f, 4.0f), 0.0f});
        }
        owner_.push_back(int(k));
        companion_.push_back(1);
        data::StarInfo ci;
        ci.designation = h.gaiaDr4.empty() ? h.name + " companion" : "Gaia DR4 " + h.gaiaDr4;
        ci.spectralType = h.companionType.empty() ? "Companion of " + h.name : h.companionType;
        ci.raDeg = h.raDeg;
        ci.decDeg = h.decDeg;
        info.push_back(std::move(ci));
    }
    pos_.assign(owner_.size(), DVec3{});
    update(jd, catalog);
}

void BlackHoleSystems::update(double jd, data::StarCatalog& catalog) {
    if (!holes_) return;
    for (size_t k = 0; k < holeRecord_.size(); ++k) {
        DVec3 hole, comp;
        holes_->all()[k].place(jd, hole, comp);
        const uint32_t r = holeRecord_[k] - first_;
        pos_[r] = hole;
        if (r + 1 < owner_.size() && companion_[r + 1]) pos_[r + 1] = comp;
    }
    for (size_t r = 0; r < pos_.size(); ++r) {
        auto& s = catalog.stars[first_ + r];
        s.x = float(pos_[r].x), s.y = float(pos_[r].y), s.z = float(pos_[r].z);
    }
}

double BlackHoleSystems::approachDistancePc(int i) const {
    const data::BlackHole& h = hole(i);
    const double rs = h.schwarzschildPc();
    // The Einstein ring about 30 degrees across (it grows as the square root of 1 / distance):
    // theta_E = sqrt(2 Rs / D).
    double d = 2.0 * rs / (0.26 * 0.26);
    // A disc: in view, about two thirds of the screen's height across.
    if (h.disc == data::Disc::Active || h.disc == data::Disc::Quiet) {
        const double outer = std::isfinite(h.discOuterAu) ? h.discOuterAu * data::kAuPc : 0.0;
        // Most of a disc's light is in its inner part: frame the inner thousand Schwarzschild radii.
        d = std::max(d, std::min(outer, 1000.0 * rs) * 2.5);
    }
    if (h.disc == data::Disc::Faint) d = std::max(d, 60.0 * rs);
    return d;
}

}  // namespace sc
