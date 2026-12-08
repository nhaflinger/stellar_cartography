#pragma once

// Black holes as catalogue records, appended after the Solar System's bodies (moving records),
// so they are labelled, searched, picked, selected and travelled to like stars. A black hole's
// record is dark (flag BlackHole: no point is drawn; it is always named where it is on screen),
// and a Gaia black hole's luminous companion is a star record of its own on its orbit, both
// placed by date about their barycentre. The lensing and the discs: render/BlackHoleLens.

#include <cstdint>
#include <vector>

#include "core/Math.h"
#include "data/BlackHoles.h"
#include "data/StarCatalog.h"
#include "data/StarInfo.h"

namespace sc {

class BlackHoleSystems {
public:
    // Appends the records (and their physics, if loaded) and info. Call once, after the bodies.
    void attach(const data::BlackHoles& holes, data::StarCatalog& catalog, std::vector<data::StarInfo>& info, double jd);
    // Places every system on date jd and rewrites its records' positions.
    void update(double jd, data::StarCatalog& catalog);

    bool empty() const { return holes_ == nullptr || holes_->empty(); }
    uint32_t first() const { return first_; }
    uint32_t count() const { return uint32_t(owner_.size()); }
    bool owns(uint32_t record) const { return holes_ && record >= first_ && record < first_ + count(); }
    // The black hole a record belongs to (its own, or its companion's), or -1.
    int holeOf(uint32_t record) const { return owns(record) ? owner_[record - first_] : -1; }
    bool isHole(uint32_t record) const { return owns(record) && !companion_[record - first_]; }
    bool isCompanion(uint32_t record) const { return owns(record) && companion_[record - first_]; }
    uint32_t recordOf(int hole) const { return holeRecord_[size_t(hole)]; }
    const data::BlackHole& hole(int i) const { return holes_->all()[size_t(i)]; }
    const std::vector<data::BlackHole>& all() const { return holes_->all(); }
    // Full precision (parsecs): a float record is several AU out at a kiloparsec.
    DVec3 positionPc(uint32_t record) const { return pos_[record - first_]; }
    DVec3 holePc(int hole) const { return pos_[holeRecord_[size_t(hole)] - first_]; }

    // A distance to stop from on arrival: the disc in view, or the lensing a fair part of it.
    double approachDistancePc(int hole) const;

private:
    const data::BlackHoles* holes_ = nullptr;
    uint32_t first_ = 0;
    std::vector<int> owner_;          // per record: its black hole
    std::vector<uint8_t> companion_;  // per record: 1 = the companion star
    std::vector<uint32_t> holeRecord_;
    std::vector<DVec3> pos_;
};

}  // namespace sc
