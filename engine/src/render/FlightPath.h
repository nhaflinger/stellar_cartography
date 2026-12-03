#pragma once

#include <functional>
#include <vector>

#include "core/Math.h"

namespace sc {

// The route of a fly-to, as a ship would fly it: leave along the current view direction, sweep
// through a turn of small radius (a few AU) until heading straight for the star, then run straight
// in to the stopping distance.
//
// Distances along a trip span many orders of magnitude, so the route has a local scale sigma: about
// the turn radius at the start, growing with distance travelled (the departure), and shrinking with
// the distance to the star at the end (the arrival). Motion is measured in tau = integral of ds /
// sigma: moving uniformly in tau means speed proportional to sigma, slow through the turn,
// accelerating away, decelerating in. The ribbon's width and drop below the camera scale with sigma
// too, so it keeps a steady size on screen. A pace weight (slow-downs) gives weighted time tw.
class FlightPath {
public:
    struct Sample {
        DVec3 pos;
        double D;      // distance to the star
        double sigma;  // local scale
        double s;      // arc length from the start
        double tau;    // scale-relative distance travelled
        double tw;     // weighted (paced) tau
    };

    // pace(D, s) >= 1: how much slower to travel at distance D from the star, s along the route.
    void build(const DVec3& start, const DVec3& heading, const DVec3& star, double stopDistance, double turnRadius,
               const std::function<double(double, double)>& pace);

    const std::vector<Sample>& samples() const { return samples_; }
    const DVec3& star() const { return star_; }
    double totalTau() const { return samples_.back().tau; }
    double totalTw() const { return samples_.back().tw; }
    double turnLength() const { return turnLength_; }  // arc length of the opening turn
    double turnRadius() const { return turnRadius_; }
    double cruiseTau() const { return cruiseTau_; }    // tau where the local scale peaks (mid-trip)

    // Interpolated sample at a given tau or weighted tau.
    Sample atTau(double tau) const;
    Sample atTw(double tw) const;
    // Where a ship at tau looks: a point a little further along the route (the star at the end).
    DVec3 lookDirection(double tau) const;

private:
    template <typename Key> Sample interpolate(double value, Key key) const;

    std::vector<Sample> samples_;
    DVec3 star_;
    double turnLength_ = 0, turnRadius_ = 0, cruiseTau_ = 0;
};

}  // namespace sc
