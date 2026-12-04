#pragma once

// The Solar System's bodies as catalogue records: appended after the stars (flag Body), so they
// are drawn, labelled, searched, picked, selected and travelled to like stars. Their records
// move: update() places them on the date and sets each one's point brightness for the current
// viewpoint (sunlight reflected at the current phase angle). Exoplanets (data/ExoPlanets) follow
// the Solar System's bodies, placed around their stars; their points show only near their star.

#include <cstdint>
#include <set>
#include <vector>

#include "core/Math.h"
#include "data/Labels.h"
#include "data/ExoPlanets.h"
#include "data/SolarSystem.h"
#include "data/StarCatalog.h"
#include "data/StarInfo.h"

namespace sc {

class SolarBodies {
public:
    // Appends one record per body to the catalogue (and its physics, if loaded) and to info
    // (resized to the catalogue first if it does not match). Call once, before anything indexes
    // the catalogue.
    void attach(data::SolarSystem& system, data::StarCatalog& catalog, std::vector<data::StarInfo>& info, double jd);
    // Appends the exoplanets' records after the Solar System's (call after attach).
    void attachExoplanets(data::ExoPlanets& exo, data::StarCatalog& catalog, std::vector<data::StarInfo>& info, double jd);

    bool empty() const { return count() == 0; }
    size_t solarCount() const { return system_ ? system_->bodies().size() : 0; }
    size_t exoCount() const { return exo_ ? exo_->size() : 0; }
    size_t count() const { return solarCount() + exoCount(); }
    uint32_t first() const { return first_; }
    bool isBody(uint32_t record) const { return system_ && record >= first_ && record < first_ + count(); }
    bool isExoplanet(uint32_t record) const { return isBody(record) && record - first_ >= solarCount(); }
    int bodyOf(uint32_t record) const { return isBody(record) ? int(record - first_) : -1; }
    uint32_t recordOf(int body) const { return first_ + uint32_t(body); }
    uint32_t recordOf(const data::Body& b) const { return recordOf(int(&b - system_->bodies().data())); }  // Solar System bodies
    const data::SolarSystem& system() const { return *system_; }
    const data::ExoPlanets* exoplanets() const { return exo_; }
    size_t exoIndex(uint32_t record) const { return record - first_ - solarCount(); }
    uint32_t exoRecord(size_t i) const { return first_ + uint32_t(solarCount() + i); }
    const data::Body& body(uint32_t record) const {
        return isExoplanet(record) ? exo_->body(exoIndex(record)) : system_->body(size_t(bodyOf(record)));
    }
    // Where the body's light comes from (its star; the Sun at the origin), parsecs.
    DVec3 lightPc(uint32_t record) const { return isExoplanet(record) ? exo_->hostPc(exoIndex(record)) : DVec3{}; }
    // False for an exoplanet whose star is far from the camera (not placed or drawn).
    bool active(uint32_t record) const { return !isExoplanet(record) || activeHost_.count(body(record).host); }

    // Places every body on date jd and rewrites its catalogue record: position (pc) and an
    // absolute magnitude that gives its apparent magnitude as seen from eye.
    void update(double jd, const DVec3& eye, data::StarCatalog& catalog);

    // Full-precision position (parsecs); a float record is ~700 km out at Sedna's distance.
    DVec3 positionPc(uint32_t record) const {
        return isExoplanet(record) ? exo_->positionPc(exoIndex(record)) : system_->positionPc(size_t(bodyOf(record)));
    }
    double radiusPc(uint32_t record) const { return body(record).radiusAu() * data::kAuPc; }
    // Apparent magnitude of a body seen from a point (Galactic, AU from the Sun).
    double apparentMagnitude(const data::Body& b, const DVec3& fromAu) const;

    // Labels for every body.
    std::vector<data::StarLabel> labels() const;
    // "Planet", "Dwarf planet", "Moon of Jupiter" ...
    std::string kindLabel(const data::Body& b) const;

    // Planets are shown around a star within this distance of the camera.
    static constexpr double kExoShowPc = 0.05;

private:
    data::SolarSystem* system_ = nullptr;
    data::ExoPlanets* exo_ = nullptr;
    uint32_t first_ = 0;
    std::set<int64_t> activeHost_;
};

}  // namespace sc
