#include "render/FlightPath.h"

#include <algorithm>
#include <cmath>

namespace sc {

void FlightPath::build(const DVec3& start, const DVec3& heading, const DVec3& star, double stop, double turnRadius,
                       const std::function<double(const Sample&)>& pace, const DVec3* flyby) {
    star_ = star;
    samples_.clear();
    std::vector<DVec3> pts{start};

    const double D0 = length(star - start);
    const double R = std::min(turnRadius, 0.2 * D0);
    turnRadius_ = R;
    const DVec3 h0 = normalize(heading);

    // Companion flyby. B is the companion, sepC its separation from the star. The ship passes B
    // at W, half a separation out on B's side away from the line in (so B goes by on one side
    // and the destination comes into view past it), then curves into the star:
    //
    //      E -------------------> P ~~~~~~~ W (beside B) ~~~~~~~ stop point at the star
    //        straight run           Hermite 1          Hermite 2
    //
    //   u   direction of the run in (start -> W); P = W - 3 sepC u, so the run hands over to
    //       the curve a few separations before the pass.
    //   tW  heading at W: halfway between u and the direction to the star, so the ship is
    //       already turning in as it passes B.
    // Requires the start to be well outside the system (6 separations), else a plain approach.
    fliesBy_ = false;
    DVec3 W, P, tW, u;
    size_t flybyIndex = 0;
    double sepC = 0;
    if (flyby) {
        sepC = length(*flyby - star);
        if (sepC > 0 && length(*flyby - start) > 6.0 * sepC && D0 > 6.0 * sepC) {
            DVec3 in = normalize(*flyby - start);
            DVec3 off = (*flyby - star) - in * dot(*flyby - star, in);  // B's offset across the line in
            // B dead on the line in: pass on an arbitrary side.
            if (length(off) < 1e-3 * sepC) off = cross(in, std::abs(in.z) < 0.9 ? DVec3{0, 0, 1} : DVec3{1, 0, 0});
            W = *flyby + normalize(off) * (0.5 * sepC);
            u = normalize(W - start);
            P = W - u * (3.0 * sepC);
            tW = normalize(u + normalize(star - W));
            fliesBy_ = true;
            flybyStar_ = *flyby;
            flybySep_ = sepC;
        }
    }
    const DVec3 aim = fliesBy_ ? P : star;  // where the opening turn points

    // Opening turn: a circular arc of radius R in the plane of the heading and the aim point,
    // from the current heading h0 until the heading points at the aim (the star, or P on a
    // flyby). With n the plane's normal and b = n x h0 the in-plane direction toward the aim's
    // side, the arc's centre is C = start + R b, and after turning through phi:
    //   heading h(phi) = h0 cos(phi) + b sin(phi)
    //   position E(phi) = C + R (h0 sin(phi) - b cos(phi))
    // Stepped in half degrees until the aim crosses from the left of the heading to the right
    // (the sign of (h x (aim - p)) . n flips), then bisected for the exact exit point E.
    // Note the aim moves relative to the ship as it turns, so the exit angle is not simply the
    // angle between h0 and the aim.
    DVec3 toStar = normalize(aim - start);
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
            if (dot(cross(h, aim - p), n) <= 0) {
                // Refine between the previous sample and this one.
                double lo = phi - step, hi = phi;
                for (int it = 0; it < 30; ++it) {
                    double mid = 0.5 * (lo + hi);
                    DVec3 hm = h0 * std::cos(mid) + b * std::sin(mid);
                    DVec3 pm = C + (h0 * std::sin(mid) - b * std::cos(mid)) * R;
                    (dot(cross(hm, aim - pm), n) <= 0 ? hi : lo) = mid;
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

    // Straight run from E to `to`, ending endGap short of it. Sampled geometrically: the first
    // half by distance from E (starting at 5% of the turn radius, so the departure is as finely
    // sampled as the turn), the second half by distance to the end (down to endGap, so the
    // arrival is finely sampled at every scale down to the stop distance).
    auto straight = [&](const DVec3& to, double endGap) {
        const DVec3 dir = normalize(to - E);
        const double run = std::max(length(to - E) - endGap, 0.0);
        const double half = 0.5 * run;
        constexpr int n1 = 300, n2 = 400;
        const double x0 = std::max(R * 0.05, run * 1e-12);
        for (int i = 1; i <= n1; ++i) {  // x from ~0 to half, geometric
            double x = x0 * (std::pow(half / x0 + 1.0, double(i) / n1) - 1.0);
            pts.push_back(E + dir * x);
        }
        const double Dhalf = length(to - E) - half;
        for (int i = 1; i <= n2; ++i) {  // distance to the end from Dhalf down to endGap, geometric
            double D = std::exp(std::lerp(std::log(Dhalf), std::log(endGap), double(i) / n2));
            pts.push_back(to - dir * D);
        }
    };
    // Cubic Hermite curve from p0 (tangent m0) to p1 (tangent m1); tangents scaled to the
    // segment length give a smooth, unhurried bend.
    auto hermite = [](const DVec3& p0, const DVec3& m0, const DVec3& p1, const DVec3& m1, double t) {
        double t2 = t * t, t3 = t2 * t;
        return p0 * (2 * t3 - 3 * t2 + 1) + m0 * (t3 - 2 * t2 + t) + p1 * (-2 * t3 + 3 * t2) + m1 * (t3 - t2);
    };
    if (!fliesBy_) {
        straight(star, stop);
    } else {
        // In to P (stopping a little short, where the curve's samples take over).
        const double L1 = length(W - P);
        straight(P, 0.02 * L1);
        pts.push_back(P);
        // P -> W: past the companion.
        for (int i = 1; i <= 200; ++i) pts.push_back(hermite(P, u * L1, W, tW * L1, double(i) / 200));
        flybyIndex = pts.size() - 1;
        // W -> stop point S: into the star, arriving along the line from W. The end is sampled
        // geometrically in (1 - t), as the stop distance is many orders of magnitude below the
        // separation (near t = 1 the curve is a straight line into S, distance ~ L2 (1 - t)).
        const DVec3 hEnd = normalize(star - W);
        const DVec3 S = star - hEnd * stop;
        const double L2 = length(S - W);
        const double vmin = std::min(0.5, 0.3 * stop / L2);
        constexpr int n3 = 450;
        for (int i = 1; i < n3; ++i) {
            double v = std::exp(std::lerp(0.0, std::log(vmin), double(i) / n3));  // 1 - t, geometric
            pts.push_back(hermite(W, tW * L2, S, hEnd * L2, 1.0 - v));
        }
        pts.push_back(S);
    }

    // Arc length at the pass, needed by pace() (called below) and by the camera's gaze.
    flybyS_ = 0;
    if (fliesBy_)
        for (size_t i = 1; i <= flybyIndex; ++i) flybyS_ += length(pts[i] - pts[i - 1]);

    // Per sample: arc length s, local scale sigma, direction of travel, tau (integral ds / sigma,
    // trapezoid with the geometric mean of the end sigmas, exact for geometric spacing) and
    // weighted tau tw (integral pace dtau). See the overview in FlightPath.h.
    samples_.reserve(pts.size());
    double maxSigma = -1, prevPace = 1;
    for (size_t i = 0; i < pts.size(); ++i) {
        DVec3 t = pts[std::min(i + 1, pts.size() - 1)] - pts[i > 0 ? i - 1 : 0];
        Sample smp{pts[i], length(pts[i] - star), 0, 0, 0, 0, length(t) > 0 ? normalize(t) : h0};
        if (i > 0) smp.s = samples_.back().s + length(pts[i] - pts[i - 1]);
        // Smooth minimum of the departure scale (R + s) and the arrival scale (D).
        smp.sigma = 1.0 / (1.0 / (R + smp.s) + 1.0 / std::max(smp.D, 1e-300));
        double w = pace(smp);
        if (i > 0) {
            const Sample& p = samples_.back();
            double ds = smp.s - p.s;
            double dtau = ds / std::sqrt(p.sigma * smp.sigma);
            smp.tau = p.tau + dtau;
            smp.tw = p.tw + dtau * 0.5 * (prevPace + w);
        }
        prevPace = w;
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
    return {lerp(a.pos, b.pos, f), std::lerp(a.D, b.D, f), std::lerp(a.sigma, b.sigma, f), std::lerp(a.s, b.s, f),
            std::lerp(a.tau, b.tau, f), std::lerp(a.tw, b.tw, f), normalize(lerp(a.dir, b.dir, f))};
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
