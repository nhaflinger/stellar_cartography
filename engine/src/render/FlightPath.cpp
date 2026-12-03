#include "render/FlightPath.h"

#include <algorithm>
#include <cmath>

namespace sc {

void FlightPath::build(const DVec3& start, const DVec3& heading, const DVec3& star, double stop, double turnRadius,
                       const std::function<double(double, double)>& pace) {
    star_ = star;
    samples_.clear();
    std::vector<DVec3> pts{start};

    const double D0 = length(star - start);
    const double R = std::min(turnRadius, 0.2 * D0);
    turnRadius_ = R;
    const DVec3 h0 = normalize(heading);

    // Opening turn: a circular arc of radius R in the plane of the heading and the star, from the
    // heading until the heading points at the star. h(phi) = h0 cos(phi) + b sin(phi), where b is
    // the in-plane direction toward the star's side; E(phi) = C + R (h0 sin(phi) - b cos(phi)).
    DVec3 toStar = (star - start) * (1.0 / D0);
    DVec3 n = cross(h0, toStar);
    if (length(n) < 1e-9) {
        // Star dead ahead (no turn) or dead behind (turn in the horizontal plane, or any plane).
        n = cross(h0, DVec3{0, 0, 1});
        if (length(n) < 1e-9) n = cross(h0, DVec3{1, 0, 0});
    }
    n = normalize(n);
    const DVec3 b = cross(n, h0);
    const DVec3 C = start + b * R;
    DVec3 E = start, hE = h0;
    if (dot(h0, toStar) < std::cos(0.02)) {  // more than ~1 degree off: turn
        const double step = kPi / 360.0;    // half-degree samples
        for (double phi = step; phi <= kPi + 1e-9; phi += step) {
            DVec3 h = h0 * std::cos(phi) + b * std::sin(phi);
            DVec3 p = C + (h0 * std::sin(phi) - b * std::cos(phi)) * R;
            // Stop once the heading has swung past the direction to the star.
            if (dot(cross(h, star - p), n) <= 0) {
                // Refine between the previous sample and this one.
                double lo = phi - step, hi = phi;
                for (int it = 0; it < 30; ++it) {
                    double mid = 0.5 * (lo + hi);
                    DVec3 hm = h0 * std::cos(mid) + b * std::sin(mid);
                    DVec3 pm = C + (h0 * std::sin(mid) - b * std::cos(mid)) * R;
                    (dot(cross(hm, star - pm), n) <= 0 ? hi : lo) = mid;
                }
                E = C + (h0 * std::sin(lo) - b * std::cos(lo)) * R;
                hE = h0 * std::cos(lo) + b * std::sin(lo);
                pts.push_back(E);
                break;
            }
            pts.push_back(p);
            E = p, hE = h;
        }
    }
    turnLength_ = 0;
    for (size_t i = 1; i < pts.size(); ++i) turnLength_ += length(pts[i] - pts[i - 1]);

    // Straight run from E to the stopping point: sampled geometrically away from E (departure,
    // starting at the turn's scale) and toward the star (arrival), meeting in the middle.
    const DVec3 dir = normalize(star - E);
    const double run = std::max(length(star - E) - stop, 0.0);
    const double half = 0.5 * run;
    constexpr int n1 = 300, n2 = 400;
    const double x0 = std::max(R * 0.05, run * 1e-12);
    for (int i = 1; i <= n1; ++i) {  // x from ~0 to half, geometric
        double x = x0 * (std::pow(half / x0 + 1.0, double(i) / n1) - 1.0);
        pts.push_back(E + dir * x);
    }
    const double Dhalf = length(star - E) - half;
    for (int i = 1; i <= n2; ++i) {  // distance to the star from Dhalf down to stop, geometric
        double D = std::exp(std::lerp(std::log(Dhalf), std::log(stop), double(i) / n2));
        pts.push_back(star - dir * D);
    }

    // Arc length, local scale, tau and weighted tau.
    samples_.reserve(pts.size());
    double maxSigma = -1;
    for (size_t i = 0; i < pts.size(); ++i) {
        Sample smp{pts[i], length(pts[i] - star), 0, 0, 0, 0};
        if (i > 0) smp.s = samples_.back().s + length(pts[i] - pts[i - 1]);
        // Smooth minimum of the departure scale (R + s) and the arrival scale (D).
        smp.sigma = 1.0 / (1.0 / (R + smp.s) + 1.0 / std::max(smp.D, 1e-300));
        if (i > 0) {
            const Sample& p = samples_.back();
            double ds = smp.s - p.s;
            double dtau = ds / std::sqrt(p.sigma * smp.sigma);
            smp.tau = p.tau + dtau;
            smp.tw = p.tw + dtau * 0.5 * (pace(p.D, p.s) + pace(smp.D, smp.s));
        }
        if (smp.sigma > maxSigma) maxSigma = smp.sigma, cruiseTau_ = smp.tau;
        samples_.push_back(smp);
    }
}

template <typename Key> FlightPath::Sample FlightPath::interpolate(double value, Key key) const {
    const auto& v = samples_;
    if (value <= key(v.front())) return v.front();
    if (value >= key(v.back())) return v.back();
    auto it = std::lower_bound(v.begin(), v.end(), value, [&](const Sample& s, double x) { return key(s) < x; });
    const Sample& b = *it;
    const Sample& a = *(it - 1);
    double f = key(b) > key(a) ? (value - key(a)) / (key(b) - key(a)) : 0.0;
    // Linear between dense samples (a few percent change in scale per step).
    return {lerp(a.pos, b.pos, f), std::lerp(a.D, b.D, f), std::lerp(a.sigma, b.sigma, f),
            std::lerp(a.s, b.s, f),  std::lerp(a.tau, b.tau, f), std::lerp(a.tw, b.tw, f)};
}

FlightPath::Sample FlightPath::atTau(double tau) const {
    return interpolate(tau, [](const Sample& s) { return s.tau; });
}

FlightPath::Sample FlightPath::atTw(double tw) const {
    return interpolate(tw, [](const Sample& s) { return s.tw; });
}

DVec3 FlightPath::lookDirection(double tau) const {
    DVec3 here = atTau(tau).pos;
    // Look ahead by a fixed scale-relative distance, so turns lead smoothly; past the end, the star.
    constexpr double ahead = 0.6;
    DVec3 there = tau + ahead < totalTau() ? atTau(tau + ahead).pos : star_;
    DVec3 d = there - here;
    double len = length(d);
    if (len <= 0) d = star_ - here, len = length(d);
    return len > 0 ? d * (1.0 / len) : DVec3{1, 0, 0};
}

}  // namespace sc
