#include "data/BlackHoles.h"

#include <cmath>

#include "data/SolarSystem.h"
#include "data/Tsv.h"

namespace sc::data {

namespace {
constexpr double kDeg = kPi / 180.0;
constexpr double kKmPerPc = 3.0856775814913673e13;

// The Thiele-Innes vectors of an orbit, in the sky's frame (east, north, away from the Sun):
// the companion sits at P X + Q Y (in units of the semi-major axis) for eccentric anomaly E,
// X = cos E - e, Y = sqrt(1 - e^2) sin E.
void thieleInnes(const BlackHole& h, DVec3& P, DVec3& Q) {
    const double w = h.omegaDeg * kDeg, W = h.nodeDeg * kDeg, i = h.inclDeg * kDeg;
    const double cw = std::cos(w), sw = std::sin(w), cW = std::cos(W), sW = std::sin(W), ci = std::cos(i), si = std::sin(i);
    // (east, north, away): B, A, C and G, F, H of the usual notation.
    P = {cw * sW + sw * cW * ci, cw * cW - sw * sW * ci, sw * si};
    Q = {-sw * sW + cw * cW * ci, -sw * cW - cw * sW * ci, cw * si};
}

DVec3 toGalactic(const BlackHole& h, const DVec3& sky) {
    const DVec3 away = normalize(h.barycentre);
    return h.east * sky.x + h.north * sky.y + away * sky.z;
}

double eccentricAnomaly(double M, double e) {
    double E = e < 0.8 ? M : kPi;
    for (int k = 0; k < 30; ++k) {
        const double d = (E - e * std::sin(E) - M) / (1.0 - e * std::cos(E));
        E -= d;
        if (std::abs(d) < 1e-12) break;
    }
    return E;
}

// A fixed pseudo-random angle per black hole (an X-ray binary's node on the sky is unknown).
double hashAngle(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) h = (h ^ c) * 16777619u;
    return double(h % 3600) * 0.1;
}
}  // namespace

double BlackHole::schwarzschildPc() const { return schwarzschildKm() / kKmPerPc; }

void BlackHole::place(double jd, DVec3& hole, DVec3& companion) const {
    hole = companion = barycentre;
    if (!hasOrbit()) return;
    DVec3 P, Q;
    thieleInnes(*this, P, Q);
    const double e = std::isfinite(ecc) ? ecc : 0.0;
    const double t0 = std::isfinite(tPeriJd) ? tPeriJd : kJ2000Jd;
    double M = std::fmod(2.0 * kPi * (jd - t0) / periodD, 2.0 * kPi);
    const double E = eccentricAnomaly(M, e);
    const DVec3 rel = toGalactic(*this, P * (std::cos(E) - e) + Q * (std::sqrt(1.0 - e * e) * std::sin(E))) * (aAu * kAuPc);
    const double m2 = std::isfinite(companionMass) ? companionMass : 0.0;
    hole = barycentre - rel * (m2 / (mass + m2));
    companion = barycentre + rel * (mass / (mass + m2));
}

DVec3 BlackHole::orbitNormal() const {
    if (!std::isfinite(inclDeg)) return normalize(cross(normalize(barycentre), east));
    DVec3 P, Q;
    thieleInnes(*this, P, Q);
    return normalize(toGalactic(*this, cross(P, Q)));
}

bool BlackHoles::load(const std::string& buildDir) {
    all_.clear();
    Tsv t(buildDir + "black_holes.tsv");
    if (!t.ok()) return false;
    while (t.next()) {
        BlackHole h;
        h.id = t.str("id");
        h.name = t.str("name");
        h.aliases = t.str("aliases");
        h.ref = t.str("ref");
        h.notes = t.str("notes");
        h.companionType = t.str("companion_type");
        h.gaiaDr4 = t.str("gaia_dr4");
        const std::string kind = t.str("kind"), disc = t.str("disc");
        h.kind = kind == "xray" ? BlackHoleKind::XRay : kind == "supermassive" ? BlackHoleKind::Supermassive : BlackHoleKind::Dormant;
        h.disc = disc == "active" ? Disc::Active : disc == "quiet" ? Disc::Quiet : disc == "faint" ? Disc::Faint : Disc::None;
        h.raDeg = t.num("ra");
        h.decDeg = t.num("dec");
        h.l = t.num("l");
        h.b = t.num("b");
        h.distPc = t.num("dist_pc");
        h.barycentre = {t.num("x"), t.num("y"), t.num("z")};
        h.east = {t.num("east_x"), t.num("east_y"), t.num("east_z")};
        h.north = {t.num("north_x"), t.num("north_y"), t.num("north_z")};
        h.mass = t.num("mass");
        h.massLo = t.num("mass_lo");
        h.massHi = t.num("mass_hi");
        h.companionMass = t.num("companion_mass");
        h.companionAbsMag = float(t.num("companion_absmag"));
        h.companionTeff = float(t.num("companion_teff"));
        h.companionRadiusRsun = float(t.num("companion_radius_rsun"));
        h.companionRgb[0] = uint8_t(t.integer("companion_r", 255));
        h.companionRgb[1] = uint8_t(t.integer("companion_g", 255));
        h.companionRgb[2] = uint8_t(t.integer("companion_b", 255));
        h.periodD = t.num("period_d");
        const double e = t.num("ecc");
        h.ecc = std::isfinite(e) ? e : 0.0;
        h.inclDeg = t.num("incl_deg");
        const double w = t.num("omega_deg"), W = t.num("node_deg");
        h.omegaDeg = std::isfinite(w) ? w : 0.0;
        h.nodeDeg = std::isfinite(W) ? W : hashAngle(h.id);
        h.tPeriJd = t.num("t_peri_jd");
        h.aAu = t.num("a_au");
        h.discOuterAu = t.num("disc_outer_au");
        if (!(h.mass > 0) || !(h.distPc > 0) || h.name.empty()) continue;
        all_.push_back(std::move(h));
    }
    return !all_.empty();
}

}  // namespace sc::data
