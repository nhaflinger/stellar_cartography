#include "app/SolarBodies.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace sc {

namespace {

constexpr double kSunRadiusKm = 695700.0;

// Lambert sphere phase function: the fraction of full-phase brightness at phase angle alpha.
double lambertPhase(double alpha) {
    return ((kPi - alpha) * std::cos(alpha) + std::sin(alpha)) / kPi;
}

}  // namespace

std::string SolarBodies::kindLabel(const data::Body& b) const {
    if (b.planet) return "Exoplanet of " + b.planet->host;
    if (b.parent >= 0) return "Moon of " + system_->body(size_t(b.parent)).name;
    std::string k = b.kind;
    if (!k.empty()) k[0] = char(std::toupper((unsigned char)k[0]));
    return k;
}

void SolarBodies::attach(data::SolarSystem& system, data::StarCatalog& catalog, std::vector<data::StarInfo>& info,
                         double jd) {
    system_ = &system;
    if (info.size() != catalog.stars.size()) info.assign(catalog.stars.size(), data::StarInfo{});
    first_ = uint32_t(catalog.stars.size());
    system.update(jd);
    const auto& bodies = system.bodies();
    // Earth's position, for magnitudes as seen from Earth.
    const int earth = system.find("earth");
    const DVec3 earthAu = earth >= 0 ? bodies[size_t(earth)].posAu : DVec3{1, 0, 0};
    for (const auto& b : bodies) {
        data::StarRecord r{};
        const DVec3 p = b.posAu * data::kAuPc;
        r.x = float(p.x), r.y = float(p.y), r.z = float(p.z);
        r.absMag = 99.0f;  // set by update()
        r.r = b.color.r, r.g = b.color.g, r.b = b.color.b;
        r.flags = data::StarFlag::Body | data::StarFlag::Named;
        catalog.stars.push_back(r);
        if (!catalog.physics.empty())
            catalog.physics.push_back({0.0f, float((std::isnan(b.radiusKm) ? 1.0 : b.radiusKm) / kSunRadiusKm), 0.0f, 0.0f});
        data::StarInfo si;
        si.name = b.name;
        si.spectralType = kindLabel(b);
        si.appMag = (&b - bodies.data()) == earth ? NAN : float(apparentMagnitude(b, earthAu));
        info.push_back(std::move(si));
    }
}

void SolarBodies::attachExoplanets(data::ExoPlanets& exo, data::StarCatalog& catalog, std::vector<data::StarInfo>& info,
                                   double jd) {
    if (!system_ || catalog.stars.size() != first_ + solarCount()) return;  // must follow the Solar System's
    exo_ = &exo;
    exo.update(jd);
    for (size_t i = 0; i < exo.size(); ++i) {
        const auto& b = exo.body(i);
        data::StarRecord r{};
        const DVec3 p = exo.positionPc(i);
        r.x = float(p.x), r.y = float(p.y), r.z = float(p.z);
        r.absMag = 99.0f;  // set by update() near its star
        r.r = b.color.r, r.g = b.color.g, r.b = b.color.b;
        r.flags = data::StarFlag::Body | data::StarFlag::Named;
        catalog.stars.push_back(r);
        if (!catalog.physics.empty()) catalog.physics.push_back({0.0f, float(b.radiusKm / kSunRadiusKm), 0.0f, 0.0f});
        data::StarInfo si;
        si.name = b.name;
        si.spectralType = kindLabel(b);
        // Also searchable by its star's other names: the star's designation (so "ε Eri b", which
        // search also reads as "epsilon eri b") and proper name ("Ran b"), with the planet's letter.
        const size_t sp = b.name.find_last_of(' ');
        if (sp != std::string::npos && size_t(b.host) < info.size()) {
            const std::string letter = b.name.substr(sp);
            const data::StarInfo& h = info[size_t(b.host)];
            if (!h.designation.empty()) si.designation = h.designation + letter;
            if (!h.name.empty()) si.alias = h.name + letter;
        }
        info.push_back(std::move(si));
    }
}

double SolarBodies::apparentMagnitude(const data::Body& b, const DVec3& fromAu) const {
    if (std::isnan(b.absMag)) return 99.0;
    const double r = std::max(length(b.posAu), 1e-9);
    const DVec3 toEye = fromAu - b.posAu;
    const double delta = std::max(length(toEye), b.radiusAu());
    const double cosAlpha = std::clamp(dot(-b.posAu, toEye) / (r * delta), -1.0, 1.0);
    const double phase = std::max(lambertPhase(std::acos(cosAlpha)), 1e-6);
    return b.absMag + 5.0 * std::log10(r * delta) - 2.5 * std::log10(phase);
}

void SolarBodies::update(double jd, const DVec3& eye, data::StarCatalog& catalog) {
    if (!system_) return;
    system_->update(jd);
    const DVec3 eyeAu = eye / data::kAuPc;
    const auto& bodies = system_->bodies();
    for (size_t i = 0; i < bodies.size(); ++i) {
        const auto& b = bodies[i];
        auto& r = catalog.stars[first_ + i];
        const DVec3 p = b.posAu * data::kAuPc;
        r.x = float(p.x), r.y = float(p.y), r.z = float(p.z);
        // The star shader takes m = absMag + 5 log10(d / 10 pc), d from the eye (float); give it
        // the absolute magnitude that yields the body's apparent magnitude from here.
        const double m = apparentMagnitude(b, eyeAu);
        const double dPc = std::max(length(p - eye), 1e-14);
        r.absMag = float(m - 5.0 * std::log10(dPc) + 5.0);
    }
    if (!exo_) return;
    exo_->update(jd);
    activeHost_.clear();
    for (size_t i = 0; i < exo_->size(); ++i) {
        const auto& b = exo_->body(i);
        auto& r = catalog.stars[exoRecord(i)];
        const DVec3 p = exo_->positionPc(i);
        r.x = float(p.x), r.y = float(p.y), r.z = float(p.z);
        const DVec3 host = exo_->hostPc(i);
        if (length(host - eye) > kExoShowPc) {
            r.absMag = 99.0f;
            continue;
        }
        activeHost_.insert(b.host);
        // Starlight reflected: the star's absolute magnitude less the fraction the planet returns,
        // albedo x phase x (R / r)^2 (the record's magnitude is applied at the planet's distance).
        const DVec3 toStar = -b.posAu, toEye = (eye - p) / data::kAuPc;
        const double rAu = std::max(length(toStar), 1e-9);
        const double cosAlpha = std::clamp(dot(toStar, toEye) / (rAu * std::max(length(toEye), 1e-12)), -1.0, 1.0);
        const double frac = b.albedo * std::max(lambertPhase(std::acos(cosAlpha)), 1e-6) *
                            std::pow(b.radiusAu() / rAu, 2.0);
        r.absMag = float(double(catalog.stars[size_t(b.host)].absMag) - 2.5 * std::log10(frac));
    }
}

std::vector<data::StarLabel> SolarBodies::labels() const {
    std::vector<data::StarLabel> out;
    if (!system_) return out;
    for (size_t i = 0; i < system_->bodies().size(); ++i) {
        data::StarLabel l;
        l.index = first_ + uint32_t(i);
        l.name = system_->bodies()[i].name;
        l.spectralType = kindLabel(system_->bodies()[i]);
        out.push_back(std::move(l));
    }
    for (size_t i = 0; i < exoCount(); ++i) {
        data::StarLabel l;
        l.index = exoRecord(i);
        l.name = exo_->body(i).name;
        l.spectralType = kindLabel(exo_->body(i));
        out.push_back(std::move(l));
    }
    return out;
}

}  // namespace sc
