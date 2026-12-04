#pragma once

// The Solar System's bodies as catalogue records: appended after the stars (flag Body), so they
// are drawn, labelled, searched, picked, selected and travelled to like stars. Their records
// move: update() places them on the date and sets each one's point brightness for the current
// viewpoint (sunlight reflected at the current phase angle).

#include <cstdint>
#include <vector>

#include "core/Math.h"
#include "data/Labels.h"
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

    bool empty() const { return count() == 0; }
    size_t count() const { return system_ ? system_->bodies().size() : 0; }
    uint32_t first() const { return first_; }
    bool isBody(uint32_t record) const { return system_ && record >= first_ && record < first_ + count(); }
    int bodyOf(uint32_t record) const { return isBody(record) ? int(record - first_) : -1; }
    uint32_t recordOf(int body) const { return first_ + uint32_t(body); }
    uint32_t recordOf(const data::Body& b) const { return recordOf(int(&b - system_->bodies().data())); }
    const data::SolarSystem& system() const { return *system_; }
    const data::Body& body(uint32_t record) const { return system_->body(size_t(bodyOf(record))); }

    // Places every body on date jd and rewrites its catalogue record: position (pc) and an
    // absolute magnitude that gives its apparent magnitude as seen from eye.
    void update(double jd, const DVec3& eye, data::StarCatalog& catalog);

    // Full-precision position (parsecs); a float record is ~700 km out at Sedna's distance.
    DVec3 positionPc(uint32_t record) const { return system_->positionPc(size_t(bodyOf(record))); }
    double radiusPc(uint32_t record) const { return body(record).radiusAu() * data::kAuPc; }
    // Apparent magnitude of a body seen from a point (Galactic, AU from the Sun).
    double apparentMagnitude(const data::Body& b, const DVec3& fromAu) const;

    // Labels for every body.
    std::vector<data::StarLabel> labels() const;
    // "Planet", "Dwarf planet", "Moon of Jupiter" ...
    std::string kindLabel(const data::Body& b) const;

private:
    data::SolarSystem* system_ = nullptr;
    uint32_t first_ = 0;
};

}  // namespace sc
