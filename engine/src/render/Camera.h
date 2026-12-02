#pragma once

#include <vector>

#include "core/Math.h"
#include "render/View.h"

namespace sc {

// Orbit camera around a target point, with exponential smoothing toward a goal state.
// Galactic +Z (North Galactic Pole) is "up".
class OrbitCamera {
public:
    struct State {
        DVec3 target{0, 0, 0};
        double distance = 12.0;  // parsecs from target
        double yaw = -2.2;       // radians, around +Z, 0 = looking from +X
        double pitch = 0.35;     // radians above the Galactic plane
    };

    State current, goal;
    double fovY = 60.0 * kPi / 180.0;
    double smoothing = 10.0;  // 1/s; higher = snappier

    void update(double dt);
    void snap() { current = goal; }

    void orbit(double dYaw, double dPitch);
    void zoom(double factor);                    // distance *= factor
    void pan(double right, double up);           // in units of the current distance
    void moveForward(double amount);             // along the view direction, keeps distance
    void jumpTo(const State& s) { goal = s; flight_.active = false; }

    // Animated flight to a star: the camera turns to face the target while it flies straight at it,
    // stopping at distance. One motion, like a ship heading for the star. Ends orbiting the target.
    // Any zoom, pan, orbit or jump cancels it.
    // companions: distances (parsecs) from the target to nearby stars, e.g. a binary companion. A
    // companion swings across the view fastest when the camera's distance to the target is about
    // its separation, so the approach slows down around there rather than whipping it past.
    // targetRadius: the destination's radius (parsecs); the approach also slows while its disk
    // grows through a few to a few tens of pixels, where the point-to-sphere hand-over is seen.
    void flyTo(const DVec3& target, double distance, const std::vector<double>& companions = {},
               double targetRadius = 0.0);
    bool flying() const { return flight_.active; }

    DVec3 eye() const;
    DVec3 forward() const;  // unit, eye -> target
    View makeView(uint32_t width, uint32_t height, float pixelScale) const;

private:
    struct Flight {
        bool active = false;
        double t = 0, duration = 1;
        DVec3 star;                 // destination
        DVec3 approach;             // unit vector, star -> start eye: the line we fly in along
        double logD0 = 0, logD1 = 0;  // log distance to the star, start and end
        DVec3 forward0, forward1;   // view direction at the start, and facing the star
        double turnAngle = 0;       // radians between them
        std::vector<double> time;   // cumulative approach time at log distances logD0 -> logD1
    } flight_;
};

}  // namespace sc
