#pragma once

#include <vector>

#include "core/Math.h"
#include "render/FlightPath.h"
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

    void snap() { current = goal; }

    void orbit(double dYaw, double dPitch);
    void zoom(double factor);                    // distance *= factor
    void pan(double right, double up);           // in units of the current distance
    void moveForward(double amount);             // along the view direction, keeps distance
    void jumpTo(const State& s) { goal = s; cancelFlight(); }

    // Fly to a star along a drawn route: the route is plotted (the camera turns to look down it),
    // there is a pause, then the camera flies it like a ship: leaving along the current view,
    // sweeping slowly through a turn of a few AU onto the star, speeding up and running straight
    // in to `distance`. Ends orbiting the target.
    // landmarks: stars to take in on the way (the rest of the destination's system); the flight
    // slows wherever one would sweep fast across the view.
    // flyby: a close companion of the target to swing past on the way in (see FlightPath).
    // targetRadius: the target's radius (parsecs); the approach also slows while its disk grows
    // through a few to a few tens of pixels, where the point-to-sphere hand-over is seen.
    // Any zoom, pan, orbit or jump cancels the flight.
    void flyTo(const DVec3& target, double distance, const std::vector<DVec3>& landmarks = {},
               double targetRadius = 0.0, const DVec3* flyby = nullptr);

    // What a route display needs this frame (FlightRibbon).
    struct RouteDisplay {
        const FlightPath* path = nullptr;
        double fromTau = 0;      // draw from here (the camera's position along the route)...
        double toTau = 0;        // ...to here (grows while the route is being plotted)
        float opacity = 0;       // fades in while plotting, out after arrival or cancel
    };
    RouteDisplay route() const;
    int flightPhase() const { return int(flight_.phase); }
    double flightClock() const { return flight_.t; }
    void update(double dt);
    bool flying() const { return flight_.phase != Phase::None; }
    // Speed along the route (parsecs per second of display time); 0 except while flying it.
    double speed() const { return flight_.phase == Phase::Fly ? flight_.speed : 0.0; }

    // Zoom distance for exposure (auto-gain). While flying, the orbit distance is the distance to
    // the destination, a jump from the user's zoom when the flight starts; this instead holds the
    // zoom at the start through plotting and blends to the arrival distance along the flight.
    double exposureDistance() const;

    DVec3 eye() const;
    DVec3 forward() const;  // unit, eye -> target
    View makeView(uint32_t width, uint32_t height, float pixelScale) const;

private:
    enum class Phase { None, Plot, Pause, Fly };
    struct Flight {
        Phase phase = Phase::None;
        double t = 0;                // seconds into the current phase
        double flyDuration = 1;
        FlightPath path;
        DVec3 forward0;              // view direction when the flight was requested
        double tau = 0;              // camera position along the route
        double turnTau = 0;          // where the opening turn ends
        double speed = 0;            // pc/s, last step
        double zoom0 = 1, zoom1 = 1;  // exposure distance at departure and arrival
        double progress = 0;         // eased flight progress 0..1
        double routeOpacity = 0;     // displayed route opacity (fades after arrival)
    } flight_;
    void cancelFlight();
    void setPose(const DVec3& eye, const DVec3& forward, double targetDistance);
};

}  // namespace sc
