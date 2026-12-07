#include "data/Nebulae.h"

#include "data/SolarSystem.h"
#include "data/Tsv.h"

#include <algorithm>
#include <cstdio>

namespace sc::data {

namespace {
constexpr double kDeg = kPi / 180.0;

// A PNG's width in pixels, from its header (0 if it is not a readable PNG).
uint32_t pngWidth(const std::string& path) {
    unsigned char h[24] = {};
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    const size_t n = std::fread(h, 1, sizeof h, f);
    std::fclose(f);
    if (n != sizeof h || h[1] != 'P' || h[2] != 'N' || h[3] != 'G') return 0;
    return uint32_t(h[16]) << 24 | uint32_t(h[17]) << 16 | uint32_t(h[18]) << 8 | uint32_t(h[19]);
}

DVec3 unitIcrs(double raDeg, double decDeg) {
    const double a = raDeg * kDeg, d = decDeg * kDeg;
    return {std::cos(d) * std::cos(a), std::cos(d) * std::sin(a), std::sin(d)};
}
}  // namespace

bool Nebulae::load(const std::string& buildDir) {
    all_.clear();
    Tsv t(buildDir + "nebulae.tsv");
    if (!t.ok()) return false;
    const DVec3 pole = kIcrsToGalactic * DVec3{0, 0, 1};  // the celestial north pole, Galactic
    while (t.next()) {
        Nebula n;
        n.id = t.str("id");
        n.name = t.str("name");
        n.aliases = t.str("aliases");
        n.kind = t.str("kind");
        n.simbadId = t.str("simbad_id");
        n.texture = t.str("texture");
        n.credit = t.str("credit");
        n.licence = t.str("licence");
        n.sourceUrl = t.str("source_url");
        n.distRef = t.str("dist_ref");
        n.description = t.str("description");
        n.raDeg = t.num("ra_deg");
        n.decDeg = t.num("dec_deg");
        n.distPc = t.num("dist_pc");
        n.widthArcmin = t.num("width_arcmin");
        n.heightArcmin = t.num("height_arcmin");
        n.northDeg = t.num("north_deg");
        n.vmag = float(t.num("vmag"));
        n.peak = float(t.num("peak"));
        const double ep = t.num("expose_peak");  // NaN (absent or empty): the card's own peak
        n.exposePeak = ep > 0 ? float(ep) : n.peak;
        const double mb = t.num("max_boost");  // NaN (absent or empty): no limit of its own
        n.maxBoost = mb > 0 ? float(mb) : 0.0f;
        n.galaxy = t.num("galaxy") == 1.0;  // NaN (no column) is false
        // A card without an image (a dark cloud) is a name, a place and a description.
        if (!(n.distPc > 0 && n.widthArcmin > 0 && n.heightArcmin > 0)) continue;
        if (!n.texture.empty() && !(n.peak > 0)) continue;

        // Seen from the Sun: north up, east left (west right), then turned so north is northDeg
        // clockwise of the image's vertical.
        n.normal = normalize(kIcrsToGalactic * unitIcrs(n.raDeg, n.decDeg));
        const DVec3 north = normalize(pole - n.normal * dot(pole, n.normal));
        const DVec3 west = normalize(cross(n.normal, north));
        const double phi = n.northDeg * kDeg;
        const DVec3 right = north * std::sin(phi) + west * std::cos(phi);
        const DVec3 up = north * std::cos(phi) - west * std::sin(phi);
        n.center = n.normal * n.distPc;
        n.halfRight = right * (n.distPc * std::tan(0.5 * n.widthArcmin / 60.0 * kDeg));
        n.halfUp = up * (n.distPc * std::tan(0.5 * n.heightArcmin / 60.0 * kDeg));
        if (n.texture.empty()) n.texelArcsec = 0.0f;
        else if (const uint32_t w = pngWidth(buildDir + "textures/" + n.texture)) n.texelArcsec = float(n.widthArcmin * 60.0 / w);
        all_.push_back(std::move(n));
    }
    return !all_.empty();
}

bool Nebula::cardUv(const DVec3& eye, const DVec3& dir, double& u, double& v) const {
    const double denom = dot(dir, normal);
    if (std::abs(denom) < 1e-12) return false;
    const double t = dot(center - eye, normal) / denom;
    if (!(t > 0)) return false;
    const DVec3 off = eye + dir * t - center;
    const double hr = length(halfRight), hu = length(halfUp);
    u = 0.5 + 0.5 * dot(off, halfRight) / (hr * hr);
    v = 0.5 - 0.5 * dot(off, halfUp) / (hu * hu);
    return true;
}

}  // namespace sc::data
