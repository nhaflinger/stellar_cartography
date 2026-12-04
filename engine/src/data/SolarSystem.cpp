#include "data/SolarSystem.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "data/Tsv.h"

namespace sc::data {

const DMat3 kIcrsToGalactic{{{-0.0548755604162154, -0.8734370902348850, -0.4838350155487132},
                             {+0.4941094278755837, -0.4448296299600112, +0.7469822444972189},
                             {-0.8676661490190047, -0.1980763734312015, +0.4559837761750669}}};

DMat3 DMat3::operator*(const DMat3& o) const {
    DMat3 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
    return r;
}

DMat3 DMat3::fromColumns(const DVec3& a, const DVec3& b, const DVec3& c) {
    return DMat3{{{a.x, b.x, c.x}, {a.y, b.y, c.y}, {a.z, b.z, c.z}}};
}

namespace {

constexpr double kDeg = kPi / 180.0;
constexpr double kObliquityJ2000 = 23.43928 * kDeg;

DVec3 radecUnit(double raDeg, double decDeg) {
    const double ra = raDeg * kDeg, dec = decDeg * kDeg;
    return {std::cos(dec) * std::cos(ra), std::cos(dec) * std::sin(ra), std::sin(dec)};
}

// A plane given by its pole (ICRF), as a basis: x along the plane's ascending node on the ICRF
// equator (RA = pole RA + 90°), z the pole. Plane coordinates -> ICRF.
DMat3 planeFromPole(double raDeg, double decDeg) {
    const DVec3 z = radecUnit(raDeg, decDeg);
    const double ra = raDeg * kDeg;
    const DVec3 x{-std::sin(ra), std::cos(ra), 0.0};
    return DMat3::fromColumns(x, cross(z, x), z);
}

// Mean ecliptic and equinox of J2000 -> ICRF.
DMat3 eclipticToIcrs() {
    const double c = std::cos(kObliquityJ2000), s = std::sin(kObliquityJ2000);
    return DMat3{{{1, 0, 0}, {0, c, -s}, {0, s, c}}};
}

double wrapDeg(double d) {
    d = std::fmod(d, 360.0);
    return d < 0 ? d + 360.0 : d;
}

// Kepler's equation M = E - e sin E (radians), elliptical orbits.
double solveKepler(double M, double e) {
    M = std::remainder(M, 2.0 * kPi);
    double E = e < 0.8 ? M : (M < 0 ? -kPi : kPi);
    for (int i = 0; i < 30; ++i) {
        const double f = E - e * std::sin(E) - M;
        const double d = f / (1.0 - e * std::cos(E));
        E -= d;
        if (std::abs(d) < 1e-13) break;
    }
    return E;
}

// The hyperbolic Kepler equation M = e sinh H - H (radians).
double solveHyperbolic(double M, double e) {
    double H = M >= 0 ? std::log(2.0 * M / e + 1.8) : -std::log(-2.0 * M / e + 1.8);
    for (int i = 0; i < 50; ++i) {
        const double d = (e * std::sinh(H) - H - M) / (e * std::cosh(H) - 1.0);
        H -= d;
        if (std::abs(d) < 1e-13) break;
    }
    return H;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

}  // namespace

bool SolarSystem::load(const std::string& buildDir) {
    bodies_.clear();
    dir_ = buildDir;
    Tsv t(buildDir + "/solar_system.tsv");
    if (!t.ok()) return false;
    auto orZero = [](double v) { return std::isnan(v) ? 0.0 : v; };
    while (t.next()) {
        Body b;
        b.id = t.str("id");
        b.name = t.str("name");
        b.kind = t.str("kind");
        b.category = t.str("category");
        b.parentId = t.str("parent");
        b.barycentric = t.get("orbit_of") == "barycentre";
        const std::string frame = t.str("frame");
        if (frame == "ecliptic")
            b.planeToGalactic = kIcrsToGalactic * eclipticToIcrs();
        else
            b.planeToGalactic = kIcrsToGalactic * planeFromPole(t.num("ref_pole_ra_deg"), t.num("ref_pole_dec_deg"));

        b.epochJd = t.num("epoch_jd");
        b.a = t.num("a_au");
        b.e = t.num("ecc");
        b.incl = t.num("incl_deg");
        b.node = t.num("node_deg");
        b.peri = t.num("peri_deg");
        b.meanAnom = t.num("mean_anom_deg");
        b.aRate = orZero(t.num("a_rate_au_d"));
        b.eRate = orZero(t.num("ecc_rate_d"));
        b.inclRate = orZero(t.num("incl_rate_deg_d"));
        b.nodeRate = orZero(t.num("node_rate_deg_d"));
        b.periRate = orZero(t.num("peri_rate_deg_d"));
        b.meanMotion = t.num("mean_motion_deg_d");
        b.libPeriod = t.num("libration_period_d");
        for (int k = 0; k < 3; ++k) {
            b.libSin[k] = orZero(t.num(("libration_sin" + std::to_string(k + 1) + "_deg").c_str()));
            b.libCos[k] = orZero(t.num(("libration_cos" + std::to_string(k + 1) + "_deg").c_str()));
        }
        if (std::isnan(b.a) || std::isnan(b.e) || std::isnan(b.meanMotion) || std::isnan(b.epochJd)) {
            std::fprintf(stderr, "solar_system.tsv: %s has no usable orbit, skipped\n", b.name.c_str());
            continue;
        }

        b.radiusKm = t.num("radius_km");
        b.eqRadiusKm = t.num("eq_radius_km");
        b.shapeKm[0] = t.num("shape_a_km");
        b.shapeKm[1] = t.num("shape_b_km");
        b.shapeKm[2] = t.num("shape_c_km");
        b.shapeFile = t.str("shape_file");
        b.massKg = t.num("mass_kg");
        b.albedo = t.num("albedo");
        b.absMag = t.num("abs_mag");
        b.rotPeriodH = t.num("rot_period_h");
        const double pra = t.num("pole_ra_deg"), pdec = t.num("pole_dec_deg");
        b.hasPole = !std::isnan(pra) && !std::isnan(pdec);
        if (b.hasPole) {
            b.poleRa = pra;
            b.poleDec = pdec;
            b.w0 = orZero(t.num("w0_deg"));
            b.wRate = orZero(t.num("w_rate_deg_d"));
        } else if (!std::isnan(b.rotPeriodH) && b.rotPeriodH != 0) {
            b.wRate = 360.0 / (b.rotPeriodH / 24.0);
        }
        b.synchronous = t.integer("synchronous", 0) != 0;
        b.rotationModel = t.str("rotation_model");
        b.color = {uint8_t(t.integer("color_r", 180)), uint8_t(t.integer("color_g", 180)),
                   uint8_t(t.integer("color_b", 180))};
        b.texture = t.str("texture");
        b.syntheticTexture = t.integer("texture_synthetic", 0) != 0;
        b.nightTexture = t.str("night_texture");
        b.cloudTexture = t.str("cloud_texture");
        b.ringTexture = t.str("ring_texture");
        b.ringInnerKm = t.num("ring_inner_km");
        b.ringOuterKm = t.num("ring_outer_km");
        const char* atmoCols[4] = {"atmo_r", "atmo_g", "atmo_b", "atmo_strength"};
        for (int k = 0; k < 4; ++k) b.atmo[k] = float(orZero(t.num(atmoCols[k])));
        b.source = t.str("source");
        bodies_.push_back(std::move(b));
    }

    // Link parents; a moon whose parent is missing cannot be placed.
    for (size_t i = 0; i < bodies_.size(); ++i) {
        Body& b = bodies_[i];
        if (b.parentId == "sun") continue;
        b.parent = find(b.parentId);
        if (b.parent < 0) std::fprintf(stderr, "solar_system.tsv: %s orbits unknown %s\n", b.name.c_str(), b.parentId.c_str());
    }
    std::erase_if(bodies_, [](const Body& b) { return b.parentId != "sun" && b.parent < 0; });
    for (auto& b : bodies_) b.parent = b.parentId == "sun" ? -1 : find(b.parentId);
    for (size_t i = 0; i < bodies_.size(); ++i)
        if (bodies_[i].parent >= 0) bodies_[size_t(bodies_[i].parent)].moons.push_back(int(i));
    update(jd_);
    return true;
}

int SolarSystem::find(const std::string& idOrName) const {
    const std::string key = lower(idOrName);
    for (size_t i = 0; i < bodies_.size(); ++i)
        if (bodies_[i].id == key || lower(bodies_[i].name) == key) return int(i);
    return -1;
}

SolarSystem::Elements SolarSystem::elementsAt(const Body& b, double jd) {
    const double dt = jd - b.epochJd;
    double M = b.meanAnom + b.meanMotion * dt;
    if (!std::isnan(b.libPeriod) && b.libPeriod > 0) {
        const double w = 2.0 * kPi * dt / b.libPeriod;
        for (int k = 0; k < 3; ++k) M += b.libSin[k] * std::sin((k + 1) * w) + b.libCos[k] * std::cos((k + 1) * w);
    }
    // A hyperbolic orbit's mean anomaly does not wrap; an ellipse's eccentricity stays below 1.
    return {b.a + b.aRate * dt,
            b.hyperbolic() ? b.e : std::clamp(b.e + b.eRate * dt, 0.0, 0.999),
            (b.incl + b.inclRate * dt) * kDeg,
            (b.node + b.nodeRate * dt) * kDeg,
            (b.peri + b.periRate * dt) * kDeg,
            (b.hyperbolic() ? M : wrapDeg(M)) * kDeg};
}

DVec3 SolarSystem::inPlane(const Elements& el, double E) {
    // Perifocal position, then rotate by the argument of periapsis, inclination and node.
    double xp, yp;
    if (el.e >= 1.0) {  // hyperbola: a < 0
        xp = el.a * (std::cosh(E) - el.e);
        yp = -el.a * std::sqrt(el.e * el.e - 1.0) * std::sinh(E);
    } else {
        xp = el.a * (std::cos(E) - el.e);
        yp = el.a * std::sqrt(1.0 - el.e * el.e) * std::sin(E);
    }
    const double cw = std::cos(el.peri), sw = std::sin(el.peri);
    const double cO = std::cos(el.node), sO = std::sin(el.node);
    const double ci = std::cos(el.incl), si = std::sin(el.incl);
    const double x1 = cw * xp - sw * yp, y1 = sw * xp + cw * yp;
    return {cO * x1 - sO * ci * y1, sO * x1 + cO * ci * y1, si * y1};
}

DVec3 SolarSystem::relativePosition(size_t i, double jd) const { return orbitPosition(bodies_[i], jd); }

DVec3 SolarSystem::orbitPosition(const Body& b, double jd) {
    const Elements el = elementsAt(b, jd);
    return b.planeToGalactic * inPlane(el, el.e >= 1.0 ? solveHyperbolic(el.M, el.e) : solveKepler(el.M, el.e));
}

std::vector<DVec3> SolarSystem::orbit(size_t i, int segments) const {
    const Body& b = bodies_[i];
    const Elements el = elementsAt(b, jd_);
    std::vector<DVec3> pts;
    pts.reserve(size_t(segments) + 1);
    // Even steps in eccentric anomaly bunch points near periapsis, where an eccentric orbit curves most.
    // A hyperbola: the arc out to H = +-3 (about 10 times the perihelion distance).
    for (int k = 0; k <= segments; ++k) {
        const double E = el.e >= 1.0 ? -3.0 + 6.0 * k / segments : 2.0 * kPi * k / segments;
        pts.push_back(b.planeToGalactic * inPlane(el, E));
    }
    return pts;
}

double SolarSystem::orbitalPeriodDays(size_t i) const {
    if (bodies_[i].hyperbolic()) return NAN;
    const double n = bodies_[i].meanMotion + bodies_[i].periRate + bodies_[i].nodeRate;
    return n != 0 ? 360.0 / std::abs(n) : NAN;
}

void SolarSystem::update(double jd) {
    jd_ = jd;
    // Bodies orbiting the Sun first, then moons (relative to their parent).
    std::vector<DVec3> rel(bodies_.size());
    for (size_t i = 0; i < bodies_.size(); ++i) rel[i] = relativePosition(i, jd);
    for (size_t i = 0; i < bodies_.size(); ++i) {
        Body& b = bodies_[i];
        if (b.parent >= 0) continue;
        b.posAu = b.baryAu = rel[i];
        if (b.barycentric && !std::isnan(b.massKg)) {
            // The elements are the barycentre's: shift the body opposite its moons (those whose
            // orbits are about the body; the light circumbinary ones are left out).
            double mTotal = b.massKg;
            DVec3 weighted{};
            for (int m : b.moons) {
                const double mm = bodies_[size_t(m)].massKg;
                if (std::isnan(mm) || bodies_[size_t(m)].barycentric) continue;
                mTotal += mm;
                weighted += rel[size_t(m)] * mm;
            }
            b.posAu -= weighted / mTotal;
        }
    }
    for (size_t i = 0; i < bodies_.size(); ++i) {
        Body& b = bodies_[i];
        if (b.parent < 0) continue;
        const Body& p = bodies_[size_t(b.parent)];
        b.posAu = (b.barycentric ? p.baryAu : p.posAu) + rel[i];
        b.baryAu = b.posAu;
    }

    // Orientation: the IAU pole and prime meridian; otherwise the orbit's pole, spinning at the
    // rotation period (a synchronous moon: one face to its planet).
    const double d = jd - kJ2000Jd;
    for (size_t i = 0; i < bodies_.size(); ++i) {
        Body& b = bodies_[i];
        DVec3 pole, node;
        double W;
        if (b.hasPole) {
            pole = kIcrsToGalactic * radecUnit(b.poleRa, b.poleDec);
            const double ra = b.poleRa * kDeg;
            node = kIcrsToGalactic * DVec3{-std::sin(ra), std::cos(ra), 0.0};
            W = (b.w0 + b.wRate * d) * kDeg;
        } else {
            const Elements el = elementsAt(b, jd);
            pole = b.planeToGalactic * DVec3{std::sin(el.node) * std::sin(el.incl),
                                             -std::cos(el.node) * std::sin(el.incl), std::cos(el.incl)};
            node = b.planeToGalactic * DVec3{std::cos(el.node), std::sin(el.node), 0.0};
            if (b.synchronous && b.parent >= 0) {
                // Prime meridian toward the planet.
                const DVec3 toParent = normalize(-rel[i]);
                const DVec3 east = cross(pole, node);
                W = std::atan2(dot(toParent, east), dot(toParent, node));
            } else {
                W = b.wRate * d * kDeg;
            }
        }
        node = normalize(node - pole * dot(node, pole));
        const DVec3 east = cross(pole, node);
        const DVec3 x = node * std::cos(W) + east * std::sin(W);
        b.orientation = DMat3::fromColumns(x, cross(pole, x), pole);
    }
}

}  // namespace sc::data
