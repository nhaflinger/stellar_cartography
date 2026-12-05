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
    static constexpr double kNormalFov = 60.0 * kPi / 180.0;
    static constexpr double kMaxMagnification = 2500.0;  // the scope's limit: a ~1.4' field
    double fovY = kNormalFov;   // this frame's vertical field of view; eases toward fovGoal
    double fovGoal = kNormalFov;
    double smoothing = 10.0;  // 1/s; higher = snappier

    void snap() { current = goal; }

    void orbit(double dYaw, double dPitch);
    void zoom(double factor);                    // distance *= factor
    void pan(double right, double up);           // in units of the current distance
    void moveForward(double amount);             // along the view direction, keeps distance
    void jumpTo(const State& s) { scopeUp(false); hold_ = {}; goal = s; cancelFlight(); }

    // The scope: magnifies the sky from where the camera is. The eye stays put, the view turns
    // about it and the field narrows, down to kNormalFov / kMaxMagnification. Starting a flight or
    // a jump takes it down.
    void scopeUp(bool on);
    bool scopeOn() const { return scope_.on; }
    // Turns the view about the eye (radians at 1x; scaled by the field, so a drag moves the sky
    // under the pointer at any magnification).
    void scopeLook(double dYaw, double dPitch);
    void scopeMagnify(double factor);              // field /= factor
    // Puts the scope up and slews it to look along dir (unit) with this vertical field.
    void scopeAt(const DVec3& dir, double fov);
    double magnification() const { return kNormalFov / fovY; }
    // Moves everything the camera holds (its target, goal and any reticle approach) by d: keeps
    // the view riding along with a moving body. A route flight's path is not moved.
    void translate(const DVec3& d);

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

    // Reticle approach (the default travel style; flyTo above is the "route" style). Modelled on
    // the stellar cartography room in Star Trek Generations, where the display puts a reticle on
    // a region, seems to zoom in on it, then puts a reticle on the destination and zooms again.
    // Two stages, each a lock-on then a dive:
    //   Align   only if the star is off screen or near the edge: turn to centre it.
    //   Lock 1  a wide sight closes on the region around the star: its system (regionRadius,
    //           the companions' extent) or, for a lone star, a region sized so the two dives
    //           are about equal in log distance.
    //   Dive 1  in until that region fills most of the view.
    //   Lock 2  a tight sight closes on the star itself.
    //   Dive 2  in to `distance`, centring the star at the end; ends orbiting it like flyTo.
    // Each dive translates straight down the line of sight with the view held fixed, so the star
    // stays under the sight and the field streams out around it: a translation that reads as a
    // zoom. Distance falls exponentially (steady in log distance, eased at both ends). Stage 1
    // is skipped when the camera is already inside or close to the region.
    // Any zoom, pan, orbit or jump cancels it.
    void approach(const DVec3& target, double distance, double regionRadius = 0.0);

    // A reticle approach that arrives on a line: during the dives the line of approach swings onto
    // `axis` (unit, toward the target), so the camera ends at target - axis * distance looking
    // along it. Then the view is held on that line: orbiting and panning do nothing, and zooming
    // moves along it, between minDistance and maxDistance from the target. For a nebula's image,
    // which is right only along Earth's line of sight. Jumps, flights and the scope release it.
    void approachOnAxis(const DVec3& target, double distance, const DVec3& axis, double minDistance, double maxDistance);
    bool held() const { return hold_.on; }
    void release() { hold_ = {}; }

    // What the reticle overlay needs this frame.
    struct ReticleDisplay {
        DVec3 star;
        int stage = 2;            // 1 = the region, 2 = the star
        int stages = 2;           // 1 when the region stage was skipped
        double regionRadius = 0;  // stage 1: the region's radius (pc)
        float lock = 0;           // this stage's lock-on animation 0..1 (0 while aligning)
        float dive = 0;           // this stage's eased dive progress 0..1
        float opacity = 0;        // 0 = not shown; fades after arrival or cancel
    };
    ReticleDisplay reticle() const;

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
    double speed() const {
        return flight_.phase == Phase::Fly || flight_.phase == Phase::Dive ? flight_.speed : 0.0;
    }

    // Zoom distance for exposure (auto-gain). While flying, the orbit distance is the distance to
    // the destination, a jump from the user's zoom when the flight starts; this instead holds the
    // zoom at the start through plotting and blends to the arrival distance along the flight.
    double exposureDistance() const;

    DVec3 eye() const;
    DVec3 forward() const;  // unit, eye -> target
    View makeView(uint32_t width, uint32_t height, float pixelScale) const;

private:
    enum class Phase { None, Plot, Pause, Fly, Align, Lock, Dive };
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
        // Reticle approach.
        DVec3 star, eye0, look0;     // destination; where this stage starts and the view direction
        DVec3 approachFrom;          // the line of approach at the start (unit, toward the star)
        DVec3 axis;                  // approachOnAxis: the line it swings onto (zero: none)
        double Dstart = 1;           // distance to the star when the approach began
        double D0 = 1, D1 = 1;       // this stage's dive: from D0 to D1
        double stop = 1, regionRadius = 0, regionEnd = 0;  // final distance; stage 1 region, where its dive ends
        int stage = 2, stages = 2;
        double alignDuration = 0, diveDuration = 1;
        double reticleOpacity = 0;
    } flight_;
    struct Hold {
        bool on = false, pending = false;  // pending: on when the approach arrives
        double minDistance = 0, maxDistance = 0;
    } hold_;
    struct Scope {
        bool on = false;
        DVec3 eye;
    } scope_;
    void updateApproach(double dt);
    void cancelFlight();
    void setPose(const DVec3& eye, const DVec3& forward, double targetDistance);
};

}  // namespace sc
