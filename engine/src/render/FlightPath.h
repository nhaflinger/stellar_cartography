#pragma once

#include <functional>
#include <vector>

#include "core/Math.h"

namespace sc {

// FLY-TO: HOW A FLIGHT WORKS
// ==========================
// A fly-to is meant to read like a starship trip: the route is drawn, there is a beat, then the
// ship departs, turns onto its course, crosses the gap, and arrives. Three pieces:
//
//   FlightPath    (this file)      the route's geometry, its local scale, and its pacing.
//   OrbitCamera   (Camera.cpp)     the timeline (plot -> pause -> fly -> fade), where the camera
//                                  looks, and the pacing weights (the pace lambda in flyTo()).
//   FlightRibbon  (FlightRibbon.cpp) draws the route as an amber road below the camera.
//
// 1. GEOMETRY (FlightPath::build)
//    start --(opening turn)--> E --(straight run)--> stop point, 6 radii from the star
//
//    - Opening turn: the ship leaves exactly along the current view direction (so the first
//      moment of motion continues what you were looking at) and turns on a circle of radius R
//      until it heads straight at its aim point. R = 2 AU normally (kTurnRadius in Camera.cpp),
//      capped at 0.3 x the orbit distance (so the turn stays clear of a star you are parked next
//      to) and at 0.2 x the trip length. The turn may be anything from nothing (star dead ahead)
//      to a U-turn (star behind).
//    - Straight run: from the end of the turn E toward the aim point.
//    - Companion flyby (optional): if the destination has a close companion B (the caller picks
//      the brightest within ~2,000 AU), the run instead aims at P, a point 3 separations short
//      of W, where W is beside B (half a separation out, on B's side away from the line in). Two
//      cubic Hermite curves then take the ship P -> W (past B) -> stop point (into the star).
//      Skipped when the start is within 6 separations of the system (e.g. hopping A -> B).
//
//    Sampling: the route spans ~10 orders of magnitude (AU-scale turn, parsec-scale crossing,
//    stellar-radius stop), so samples are spaced geometrically: away from E on departure, and in
//    distance to the end on arrival. ~700-1400 samples; positions are interpolated linearly.
//
// 2. LOCAL SCALE AND TAU
//    sigma(s) = 1 / (1/(R + s) + 1/D): a smooth minimum of "distance flown, plus the turn radius"
//    (departure) and "distance to the star" (arrival). It is the size of the neighbourhood the
//    ship is in: ~R in the turn, growing to parsecs mid-trip, shrinking to the star's size at the
//    end. tau = integral ds / sigma counts how many "neighbourhoods" have been crossed (~30 for
//    a 10 pc trip). Moving at a steady rate in tau means speed proportional to sigma: slow in the
//    turn, accelerating away, decelerating in, and the scene changes at a steady visual rate.
//    cruiseTau is where sigma peaks (mid-trip, the fastest point).
//
// 3. PACING (the pace callback; weights live in OrbitCamera::flyTo)
//    pace(sample) >= 1 multiplies time spent per unit tau. tw = integral pace dtau is "weighted
//    tau", and the camera moves at a steady rate in tw (eased at both ends). Current terms:
//      +8 x sweep    a landmark star (the destination's companions) crossing the view fast:
//                    sweep = sigma sin(theta) / r, its angular rate per tau, capped at 1
//      +3 x handoff  the destination's disk growing through ~0.6% of the view height, where the
//                    point sprite hands over to the resolved sphere
//      +3 x turn     during the opening turn, easing off over the next 3 turn radii
//      +3 x pass     around the companion flyby (gaussian, width 1.5 separations)
//    Flight duration = clamp(1.5 + 0.12 x total tw, 3, 12) seconds.
//
// 4. CAMERA (OrbitCamera::update)
//    Plot (2.5 s): the route is revealed in tau (turn first and slowly) while the camera eases
//    from its old view to look down the start of the route. Pause (1 s). Fly: position from tw;
//    the camera looks at the route 0.6 tau ahead (lookDirection), so it leans into curves. On a
//    flyby it also turns its head toward the companion, only as far as keeps it ~28 deg off
//    centre, and lets go once it falls behind. Arrival: the camera orbits the star; the route
//    fades over 1.2 s. Any manual navigation cancels the flight.
//
// 5. RIBBON (FlightRibbon)
//    Width and drop below the path are set by sigma at the camera (min'd with sigma along the
//    route), so near the camera it is a road you ride above, further out it narrows in
//    perspective to a line of at least 2.5 points, and it runs straight into the star.
//
// Debugging: SC_FRAME_LOG=1 prints a "route:" summary (length, turn, tau, weighted tau, flight
// time, flyby) and per-frame position/phase; --fly NAME [--goto FROM] runs a flight from the
// command line.
class FlightPath {
public:
    struct Sample {
        DVec3 pos;
        double D;      // distance to the star
        double sigma;  // local scale
        double s;      // arc length from the start
        double tau;    // scale-relative distance travelled
        double tw;     // weighted (paced) tau
        DVec3 dir;     // direction of travel (unit)
    };

    // pace(sample) >= 1: how much slower to travel there (tau and tw of the sample are not yet set).
    // Builds the route (see the overview above). heading: the camera's view direction (the route
    // leaves along it). stopDistance: how far from the star to end. turnRadius: the opening turn
    // (shrunk to 0.2 x the trip if needed). flyby: optionally, a companion of the star to swing
    // past on the way in (skipped if the start is too close to the system for it).
    void build(const DVec3& start, const DVec3& heading, const DVec3& star, double stopDistance, double turnRadius,
               const std::function<double(const Sample&)>& pace, const DVec3* flyby = nullptr);
    bool fliesBy() const { return fliesBy_; }
    const DVec3& flybyStar() const { return flybyStar_; }  // the companion passed
    double flybyS() const { return flybyS_; }              // arc length at the pass
    double flybyScale() const { return flybySep_; }        // its separation from the star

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
    bool fliesBy_ = false;
    DVec3 flybyStar_;
    double flybyS_ = 0, flybySep_ = 0;
};

}  // namespace sc
