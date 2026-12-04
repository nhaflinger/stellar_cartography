#include "data/ExoPlanets.h"

#include <algorithm>
#include <cmath>

#include "data/Tsv.h"

namespace sc::data {

namespace {

constexpr double kDeg = kPi / 180.0;
constexpr double kEarthRadiusKm = 6371.0;
constexpr double kEarthMassKg = 5.9722e24;
constexpr double kSunRadiusKm = 695700.0;
constexpr double kSunTeffK = 5772.0;
constexpr double kTidalLockDays = 20.0;  // planets on shorter orbits keep one face to their star

// Deterministic random numbers from a name (FNV-1a, then a SplitMix64 stream).
struct Seed {
    uint64_t s;
    explicit Seed(const std::string& name) : s(1469598103934665603ULL) {
        for (unsigned char c : name) s = (s ^ c) * 1099511628211ULL;
    }
    double next() {  // [0, 1)
        uint64_t z = (s += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return double((z ^ (z >> 31)) >> 11) * 0x1.0p-53;
    }
};

}  // namespace

bool ExoPlanets::build(const std::string& buildDir, const StarExtras& extras, const StarCatalog& catalog) {
    bodies_.clear();
    hostPc_.clear();
    byHost_.clear();
    std::unordered_map<std::string, Style> styles;
    if (Tsv t(buildDir + "/exoplanet_styles.tsv"); t.ok()) {
        while (t.next()) {
            Style s;
            s.texture = t.str("texture");
            s.glowTexture = t.str("glow_texture");
            s.glow = float(t.num("glow"));
            s.albedo = float(t.num("albedo"));
            s.atmo[0] = float(t.num("atmo_r")), s.atmo[1] = float(t.num("atmo_g"));
            s.atmo[2] = float(t.num("atmo_b")), s.atmo[3] = float(t.num("atmo"));
            s.color = {uint8_t(t.num("color_r")), uint8_t(t.num("color_g")), uint8_t(t.num("color_b"))};
            styles.emplace(t.str("planet_class"), std::move(s));
        }
    }
    if (styles.empty()) return false;

    // A system's plane: an inclination to the line of sight shared by its planets (a measured
    // one where any planet has it) and a seeded orientation around the line of sight.
    std::unordered_map<int64_t, double> systemIncl;
    for (const Planet& p : extras.planets())
        if (p.hostIndex >= 0 && !std::isnan(p.inclDeg) && !systemIncl.count(p.hostIndex)) systemIncl[p.hostIndex] = p.inclDeg;

    for (const Planet& p : extras.planets()) {
        if (p.kind != "planet" || p.hostIndex < 0 || size_t(p.hostIndex) >= catalog.stars.size()) continue;
        auto st = styles.find(p.planetClass);
        if (st == styles.end()) continue;
        const double radiusEarth = !std::isnan(p.radiusEarth) ? p.radiusEarth : p.radiusEstEarth;
        if (!(radiusEarth > 0)) continue;
        const double mStar = p.hostMassMsun > 0 ? p.hostMassMsun : 1.0;
        double a = p.aAu, period = p.periodD;
        if (!(a > 0) && period > 0) a = std::cbrt(mStar * std::pow(period / 365.25, 2.0));
        if (!(period > 0) && a > 0) period = 365.25 * std::sqrt(a * a * a / mStar);
        if (!(a > 0 && period > 0)) continue;

        const StarRecord& h = catalog.stars[size_t(p.hostIndex)];
        const DVec3 hostPos{double(h.x), double(h.y), double(h.z)};
        const double hostDist = length(hostPos);
        if (!(hostDist > 0)) continue;
        Seed sys(p.host.empty() ? std::to_string(p.hostIndex) : p.host), own(p.name);

        // The orbit's pole: at the inclination i from the line of sight u (i = 90 deg: seen
        // edge-on), turned around u by the system's seeded angle.
        const DVec3 u = hostPos / hostDist;
        const DVec3 ref = std::abs(u.z) < 0.9 ? DVec3{0, 0, 1} : DVec3{1, 0, 0};
        const DVec3 e1 = normalize(cross(u, ref)), e2 = cross(u, e1);
        auto it = systemIncl.find(p.hostIndex);
        double incl = !std::isnan(p.inclDeg) ? p.inclDeg
                      : it != systemIncl.end() ? it->second + (own.next() - 0.5) * 3.0  // nearly coplanar
                                               : std::acos(1.0 - 2.0 * sys.next()) / kDeg;  // isotropic
        const double turn = 2.0 * kPi * sys.next();
        if (it == systemIncl.end() && std::isnan(p.inclDeg)) incl += (own.next() - 0.5) * 3.0;
        const DVec3 side = e1 * std::cos(turn) + e2 * std::sin(turn);
        const DVec3 pole = u * std::cos(incl * kDeg) + side * std::sin(incl * kDeg);
        const DVec3 x = normalize(cross(pole, u));  // the line of nodes on the sky

        Body b;
        b.id = "exo:" + p.name;
        b.name = p.name;
        b.kind = "exoplanet";
        b.category = p.planetClass;
        b.planet = &p;
        b.host = p.hostIndex;
        b.epochJd = kJ2000Jd;
        b.a = a;
        b.e = std::isnan(p.ecc) ? 0.0 : std::clamp(p.ecc, 0.0, 0.95);
        b.incl = 0, b.node = 0;
        b.peri = 360.0 * own.next();
        b.meanAnom = 360.0 * own.next();
        b.meanMotion = 360.0 / period;
        b.planeToGalactic = DMat3::fromColumns(x, cross(pole, x), pole);
        b.radiusKm = radiusEarth * kEarthRadiusKm;
        if (p.massEarth > 0) b.massKg = p.massEarth * kEarthMassKg;
        b.synchronous = period < kTidalLockDays;
        b.rotPeriodH = b.synchronous ? period * 24.0 : 10.0 + 20.0 * own.next();

        const Style& s = st->second;
        b.albedo = s.albedo;
        b.color = s.color;
        b.texture = s.texture;
        b.nightTexture = s.glowTexture;
        b.glow = s.glowTexture.empty() ? 0.0f : s.glow;
        std::copy(s.atmo, s.atmo + 4, b.atmo);
        for (float& c : b.tint) c = float(0.92 + 0.16 * own.next());
        // Its star's light: the luminosity and radius it is drawn with, else the archive's.
        double lum = NAN, rStar = NAN;
        if (size_t(p.hostIndex) < catalog.physics.size()) {
            lum = catalog.physics[size_t(p.hostIndex)].luminosityLsun;
            rStar = catalog.physics[size_t(p.hostIndex)].radiusRsun;
        }
        if (!(rStar > 0)) rStar = p.hostRadiusRsun > 0 ? p.hostRadiusRsun : 1.0;
        if (!(lum > 0))
            lum = p.hostTeffK > 0 ? rStar * rStar * std::pow(p.hostTeffK / kSunTeffK, 4.0)
                  : p.insolEarth > 0 ? p.insolEarth * a * a
                                     : 1.0;
        b.lightLsun = lum;
        b.lightRadiusKm = rStar * kSunRadiusKm;
        b.source = (p.catalog == "nasa" ? "NASA Exoplanet Archive"
                    : p.catalog == "toi" ? "NASA Exoplanet Archive (TESS objects of interest)"
                                         : "exoplanet.eu");
        byHost_.emplace(p.hostIndex, bodies_.size());
        bodies_.push_back(std::move(b));
        hostPc_.push_back(hostPos);
        obliquity_.push_back(25.0 * kDeg * own.next());
        spinPhase_.push_back(2.0 * kPi * own.next());
    }
    return !bodies_.empty();
}

void ExoPlanets::update(double jd) {
    const double d = jd - kJ2000Jd;
    for (size_t i = 0; i < bodies_.size(); ++i) {
        Body& b = bodies_[i];
        b.posAu = b.baryAu = SolarSystem::orbitPosition(b, jd);
        // Spin about the orbit's pole tilted by the planet's obliquity; a tidally locked planet
        // keeps its (turned) map facing the star.
        const DVec3 orbitPole = b.planeToGalactic.column(2), node = b.planeToGalactic.column(0);
        const DVec3 tiltAxis = cross(orbitPole, node);
        const double ob = b.synchronous ? 0.0 : obliquity_[i];
        const DVec3 pole = orbitPole * std::cos(ob) + tiltAxis * std::sin(ob);
        const DVec3 n0 = normalize(node - pole * dot(node, pole));
        const DVec3 east = cross(pole, n0);
        double W;
        if (b.synchronous) {
            const DVec3 toStar = normalize(-b.posAu);
            W = std::atan2(dot(toStar, east), dot(toStar, n0)) + spinPhase_[i];
        } else {
            W = spinPhase_[i] + 2.0 * kPi * d * 24.0 / b.rotPeriodH;
        }
        const DVec3 x = n0 * std::cos(W) + east * std::sin(W);
        b.orientation = DMat3::fromColumns(x, cross(pole, x), pole);
    }
}

std::vector<size_t> ExoPlanets::siblings(size_t i) const {
    std::vector<size_t> out;
    auto [lo, hi] = byHost_.equal_range(bodies_[i].host);
    for (auto it = lo; it != hi; ++it)
        if (it->second != i) out.push_back(it->second);
    std::sort(out.begin(), out.end(), [&](size_t x, size_t y) { return bodies_[x].a < bodies_[y].a; });
    return out;
}

}  // namespace sc::data
