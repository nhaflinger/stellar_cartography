#include "render/Camera.h"

#include <cstdio>
#include <cstdlib>

namespace sc {

namespace {
constexpr double kMaxPitch = 1.553;  // just short of the poles: keeps lookAt well-defined
constexpr double kMinDistance = 2e-13;  // ~6 km: close enough to orbit the smallest moons
// Zooming out stops 2 kpc from the target: the catalogue reaches ~1 kpc, so the eye stays well
// inside the sky dome's 4 kpc sphere (StarRenderSettings::skyRadiusPc).
constexpr double kMaxDistance = 2000.0;
const DVec3 kUp{0, 0, 1};

double smoothstep(double e0, double e1, double x) {
    double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

DVec3 direction(double yaw, double pitch) {
    return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
}
}  // namespace

// Fly-to timeline and tuning. The whole design is described at the top of FlightPath.h.
constexpr double kPlotSeconds = 2.5;   // route draws itself, the opening turn first
constexpr double kPauseSeconds = 1.0;  // then holds before departure
constexpr double kTurnRadius = 2.0 / 206264.8;  // opening turn: 2 AU, in parsecs
constexpr double kFadeSeconds = 1.2;   // route fades after arrival
// Reticle approach (see OrbitCamera::approach).
constexpr double kLockSeconds = 1.3;   // the sight closes in, flashes, holds (each stage)
constexpr double kReticleFadeSeconds = 0.8;

static DVec3 slerp(const DVec3& a, const DVec3& b, double t) {
    double angle = std::acos(std::clamp(dot(a, b), -1.0, 1.0));
    if (angle < 1e-6) return b;
    double s = std::sin(angle);
    return a * (std::sin((1.0 - t) * angle) / s) + b * (std::sin(t * angle) / s);
}

void OrbitCamera::flyTo(const DVec3& star, double distance, const std::vector<DVec3>& landmarks,
                        double targetRadius, const DVec3* flyby) {
    scopeUp(false);
    hold_ = {};
    Flight& f = flight_;
    const double zoom0 = exposureDistance();  // before the flight state changes (may be mid-flight)
    const DVec3 eye0 = eye();
    const DVec3 fwd0 = forward();
    const double stop = std::clamp(distance, kMinDistance, kMaxDistance);
    const double fov = kNormalFov;

    // Pace: how much longer to spend per unit tau at each point of the route (>= 1). The camera
    // moves at a steady rate in the integral of this (weighted tau, tw), so each term below
    // lingers where there is something to see. Terms (weights are the tuning knobs):
    //   sweep    a landmark star crossing the view fast. Its angular rate is speed sin(theta) / r;
    //            speed is proportional to the local scale sigma, so per unit tau the rate is
    //            w = sigma sin(theta) / r (capped at 1). For a companion at separation C of a star
    //            approached head-on from distance d this is x / (1 + x^2), x = C / d, peaking at
    //            d = C, which is where the companion visibly swings out from its host.
    //   handoff  while the target's disk grows through ~4% of the view height (log-gaussian),
    //            where the point sprite hands over to the resolved sphere (once the disk is as
    //            big as the sprite's white core; see ResolvedStars).
    //   turn     through the opening turn and easing off over the next 3 turn radii, so the turn
    //            is watched before the ship speeds away.
    //   pass     around the companion flyby, gaussian in arc length (width 1.5 separations), on
    //            top of the sweep the companion itself causes there.
    const FlightPath& path = f.path;  // turnLength() is known before build() calls pace
    auto pace = [landmarks, targetRadius, fov, &path](const FlightPath::Sample& p) {
        double sweep = 0;
        for (const DVec3& L : landmarks) {
            DVec3 rel = L - p.pos;
            double r = length(rel);
            if (r <= 0) continue;
            double w = p.sigma * length(cross(p.dir, rel)) / (r * r);
            sweep = std::max(sweep, std::min(w, 1.0));
        }
        double handoff = 0;
        if (targetRadius > 0) {
            double z = (std::log((targetRadius / p.D) / fov) - std::log(0.04)) / 0.9;
            handoff = std::exp(-0.5 * z * z);
        }
        double L = path.turnLength(), R = path.turnRadius();
        double turn = 1.0 - smoothstep(L, L + 3.0 * R, p.s);
        double pass = 0;  // linger past a companion being flown by
        if (path.fliesBy()) {
            double z = (p.s - path.flybyS()) / (1.5 * path.flybyScale());
            pass = std::exp(-0.5 * z * z);
        }
        return 1.0 + 8.0 * sweep + 3.0 * handoff + 3.0 * turn + 3.0 * pass;
    };

    if (length(star - eye0) <= 0) return;
    // Leave exactly along the current view, then sweep round onto the star. The view usually
    // points at what the camera orbits (often a star a few radii away): keep the turn well inside
    // that distance so the route swings away from it rather than through it.
    const double turnRadius = std::min(kTurnRadius, 0.3 * current.distance);
    f.path.build(eye0, fwd0, star, stop, turnRadius, pace, flyby);
    f.forward0 = fwd0;
    f.tau = 0;
    f.t = 0;
    f.phase = Phase::Plot;
    f.speed = 0;
    f.zoom0 = zoom0;
    f.zoom1 = stop;
    f.progress = 0;
    // Tau where the opening turn ends.
    f.turnTau = 0;
    for (const auto& smp : f.path.samples())
        if (smp.s <= f.path.turnLength()) f.turnTau = smp.tau;
    // Flight time grows with weighted tau: ~6.5 s for a plain 10-20 pc trip (Vega), ~11 s to
    // Sirius (flyby of Sirius B), the 12 s cap for alpha Centauri (flyby of Toliman, Proxima). At the cap, the whole
    // flight is compressed (cruise goes faster), not just the slow parts.
    f.flyDuration = std::clamp(1.5 + 0.12 * f.path.totalTw(), 3.0, 12.0);
    f.reticleOpacity = 0;  // no reticle in this style
    if (std::getenv("SC_FRAME_LOG"))
        std::fprintf(stderr,
                     "route: %s length %.4g pc, turn %.3g AU (tau %.2f), tau %.3f, cruise %.3f, weighted %.3f, fly %.2f s, "
                     "samples %zu\n",
                     f.path.fliesBy() ? "(flyby)" : "", f.path.samples().back().s, f.path.turnLength() * 206264.8, f.turnTau, f.path.totalTau(),
                     f.path.cruiseTau(), f.path.totalTw(), f.flyDuration, f.path.samples().size());
    goal = current;
}

namespace {
// Dive time from how many e-folds of distance a stage crosses.
double diveSeconds(double from, double to) { return std::clamp(1.2 + 0.26 * std::abs(std::log(from / to)), 2.0, 5.0); }
}  // namespace

void OrbitCamera::approachOnAxis(const DVec3& target, double distance, const DVec3& axis, double minDistance,
                                 double maxDistance) {
    approach(target, distance, 0.0);
    flight_.axis = normalize(axis);
    hold_ = {false, true, minDistance, maxDistance};
}

void OrbitCamera::approach(const DVec3& star, double distance, double regionRadius) {
    scopeUp(false);
    hold_ = {};
    Flight& f = flight_;
    f.axis = {};
    const double zoom0 = exposureDistance();
    const DVec3 eye0 = eye();
    const DVec3 fwd0 = forward();
    const double D0 = length(star - eye0);
    if (D0 <= 0) return;
    const DVec3 toStar = (star - eye0) / D0;
    f.star = star;
    f.eye0 = eye0;
    f.approachFrom = toStar;
    f.forward0 = fwd0;
    f.Dstart = D0;
    f.stop = std::clamp(distance, kMinDistance, kMaxDistance);
    // Stage 1 ends with the region filling ~75% of the view's half-height. Without a system,
    // pick the end distance halfway (in log) between here and the star, and size the region to it.
    const double frame = std::tan(0.75 * 0.5 * kNormalFov);
    double end = regionRadius > 0 ? regionRadius / frame : std::sqrt(D0 * f.stop);
    f.regionRadius = regionRadius > 0 ? regionRadius : end * frame;
    f.regionEnd = end;
    f.stages = end < 0.4 * D0 && end > 30.0 * f.stop ? 2 : 1;
    f.stage = 3 - f.stages;
    f.D0 = D0;
    f.D1 = f.stages == 2 ? end : f.stop;
    // Lock on where the star already is if it is comfortably on screen (within 80% of the
    // vertical half-FOV of the centre); otherwise turn to centre it first, longer for a bigger turn.
    const double angle = std::acos(std::clamp(dot(fwd0, toStar), -1.0, 1.0));
    const bool onScreen = angle < 0.8 * 0.5 * kNormalFov;
    f.alignDuration = onScreen ? 0.0 : 0.6 + 0.9 * angle / kPi;
    f.look0 = onScreen ? fwd0 : toStar;
    f.diveDuration = diveSeconds(f.D0, f.D1);
    f.phase = onScreen ? Phase::Lock : Phase::Align;
    f.t = 0;
    f.speed = 0;
    f.zoom0 = zoom0;
    f.zoom1 = f.stop;
    f.progress = 0;
    f.routeOpacity = 0;  // no route in this style
    if (std::getenv("SC_FRAME_LOG"))
        std::fprintf(stderr, "approach: %.4g pc -> %.4g pc, %d stage(s), region %.4g pc (%s) ends at %.4g pc, off-centre %.1f deg (align %.2f s)\n",
                     D0, f.stop, f.stages, f.regionRadius, regionRadius > 0 ? "system" : "sized", end, angle * 180 / kPi,
                     f.alignDuration);
    goal = current;
}

OrbitCamera::ReticleDisplay OrbitCamera::reticle() const {
    ReticleDisplay r;
    const Flight& f = flight_;
    if (f.reticleOpacity <= 0) return r;
    r.star = f.star;
    r.stage = f.stage;
    r.stages = f.stages;
    r.regionRadius = f.regionRadius;
    r.opacity = float(f.reticleOpacity);
    r.lock = f.phase == Phase::Align ? 0.0f : f.phase == Phase::Lock ? float(std::min(f.t / kLockSeconds, 1.0)) : 1.0f;
    if (f.phase == Phase::Dive) r.dive = float(std::min(f.t / f.diveDuration, 1.0));
    else r.dive = f.phase == Phase::None ? 1.0f : 0.0f;
    if (f.phase == Phase::Dive) {  // eased, as the camera moves
        double x = r.dive;
        r.dive = float(x * x * x * (x * (6.0 * x - 15.0) + 10.0));
    }
    return r;
}

void OrbitCamera::updateApproach(double dt) {
    Flight& f = flight_;
    switch (f.phase) {
        case Phase::Align: {
            double x = smoothstep(0.0, f.alignDuration, f.t);
            setPose(f.eye0, slerp(f.forward0, f.look0, x), f.D0);
            if (f.t >= f.alignDuration) f.phase = Phase::Lock, f.t = 0;
            break;
        }
        case Phase::Lock:
            f.reticleOpacity = std::min(1.0, f.reticleOpacity + dt / 0.2);
            setPose(f.eye0, f.look0, f.D0);
            if (f.t >= kLockSeconds) f.phase = Phase::Dive, f.t = 0;
            break;
        case Phase::Dive: {
            // Steady in log distance, eased (smootherstep) so it starts and ends gently.
            double x = std::min(f.t / f.diveDuration, 1.0);
            double p = x * x * x * (x * (6.0 * x - 15.0) + 10.0);
            const double D = std::exp(std::lerp(std::log(f.D0), std::log(f.D1), p));
            // Overall progress (exposure blend): how far along in log distance the whole trip is.
            f.progress = std::clamp(std::log(f.Dstart / D) / std::log(f.Dstart / f.stop), 0.0, 1.0);
            // The line of approach: straight in from where it started, or swinging onto the axis
            // over the whole trip (in log distance, so it settles well before arrival).
            const DVec3 toStar = length(f.axis) > 0 ? slerp(f.approachFrom, f.axis, smoothstep(0.0, 0.8, f.progress))
                                                    : normalize(f.star - f.eye0);
            const DVec3 eye = f.star - toStar * D;
            if (dt > 0) f.speed = length(eye - this->eye()) / dt;
            // Hold the view (the star stays under the sight); on the last dive, centre it late.
            const bool last = f.stage == 2;
            DVec3 look = last ? slerp(f.look0, toStar, smoothstep(0.55, 1.0, p)) : f.look0;
            setPose(eye, look, D);
            if (x >= 1.0) {
                if (!last) {  // region reached: lock on the star from here
                    f.stage = 2;
                    f.phase = Phase::Lock;
                    f.t = 0;
                    f.eye0 = eye;
                    f.D0 = D;
                    f.D1 = f.stop;
                    f.diveDuration = diveSeconds(f.D0, f.D1);
                    f.speed = 0;
                } else {
                    f.phase = Phase::None;
                    setPose(eye, toStar, D);
                    current.target = goal.target = f.star;
                    if (hold_.pending) hold_.on = true, hold_.pending = false;
                }
            }
            break;
        }
        default: break;
    }
}

void OrbitCamera::scopeUp(bool on) {
    if (on == scope_.on) return;
    scope_.on = on;
    if (on) {
        hold_ = {};
        cancelFlight();
        scope_.eye = eye();
        goal = current;
        fovGoal = std::min(fovGoal, kNormalFov / 8.0);
    } else {
        fovGoal = kNormalFov;
        goal.target = current.target;  // orbit on from here, around the point ahead
        goal.distance = current.distance;
    }
}

void OrbitCamera::scopeLook(double dYaw, double dPitch) {
    if (!scope_.on) return;
    const double k = fovY / kNormalFov;
    goal.yaw += dYaw * k;
    goal.pitch = std::clamp(goal.pitch + dPitch * k, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::scopeMagnify(double factor) {
    if (!scope_.on) return;
    fovGoal = std::clamp(fovGoal / factor, kNormalFov / kMaxMagnification, kNormalFov);
}

void OrbitCamera::scopeAt(const DVec3& dir, double fov) {
    scopeUp(true);
    const DVec3 back = -normalize(dir);  // orbit convention: from the target toward the eye
    double yaw = std::atan2(back.y, back.x);
    yaw += 2.0 * kPi * std::round((current.yaw - yaw) / (2.0 * kPi));  // the short way round
    goal.yaw = yaw;
    goal.pitch = std::clamp(std::asin(std::clamp(back.z, -1.0, 1.0)), -kMaxPitch, kMaxPitch);
    fovGoal = std::clamp(fov, kNormalFov / kMaxMagnification, kNormalFov);
}

void OrbitCamera::translate(const DVec3& d) {
    scope_.eye += d;
    current.target += d;
    goal.target += d;
    flight_.star += d;
    flight_.eye0 += d;
}

void OrbitCamera::cancelFlight() {
    hold_.pending = false;
    if (flight_.phase != Phase::None) flight_.phase = Phase::None;  // route then fades out
}

// Express "at eye, looking along forward" as orbit state around a point targetDistance ahead.
void OrbitCamera::setPose(const DVec3& eye, const DVec3& forward, double targetDistance) {
    DVec3 dir = -normalize(forward);
    current.yaw = std::atan2(dir.y, dir.x);
    current.pitch = std::clamp(std::asin(std::clamp(dir.z, -1.0, 1.0)), -kMaxPitch, kMaxPitch);
    current.distance = std::clamp(targetDistance, kMinDistance, kMaxDistance);
    current.target = eye - direction(current.yaw, current.pitch) * current.distance;
    goal = current;
}

OrbitCamera::RouteDisplay OrbitCamera::route() const {
    RouteDisplay r;
    const Flight& f = flight_;
    if (f.routeOpacity <= 0.0 || f.path.samples().empty()) return r;
    r.path = &f.path;
    r.fromTau = f.tau;
    r.toTau = f.path.totalTau();
    if (f.phase == Phase::Plot) {
        // Reveal in tau, eased over kPlotSeconds: 45% of the time draws the opening turn plus one
        // tau past it (slowly, it is close and large on screen), the next 35% out to cruise (mid-
        // trip), the last 20% the arrival (far away, small on screen).
        double x = smoothstep(0.0, 1.0, f.t / kPlotSeconds);
        double total = f.path.totalTau();
        double a = std::min(f.turnTau + 1.0, total);
        double b = std::clamp(f.path.cruiseTau(), a, total);
        if (x < 0.45) r.toTau = a * (x / 0.45);
        else if (x < 0.8) r.toTau = std::lerp(a, b, (x - 0.45) / 0.35);
        else r.toTau = std::lerp(b, total, (x - 0.8) / 0.2);
    }
    r.opacity = float(f.routeOpacity);
    return r;
}

void OrbitCamera::update(double dt) {
    Flight& f = flight_;
    {
        // The field eases in log, like the zoom.
        const double t = 1.0 - std::exp(-smoothing * dt);
        fovY = std::exp(lerp(std::log(fovY), std::log(fovGoal), t));
    }
    if (f.phase == Phase::Align || f.phase == Phase::Lock || f.phase == Phase::Dive) {
        f.t += dt;
        updateApproach(dt);
        return;
    }
    if (f.phase != Phase::None) {
        f.t += dt;
        const DVec3 start = f.path.samples().front().pos;
        const double D0 = f.path.samples().front().D;
        f.routeOpacity = std::min(1.0, f.routeOpacity + dt / 0.25);
        switch (f.phase) {
            case Phase::Plot:
            case Phase::Pause: {
                // Turn to look down the route while it is plotted and during the pause.
                double x = smoothstep(0.0, kPlotSeconds + kPauseSeconds, f.t + (f.phase == Phase::Pause ? kPlotSeconds : 0.0));
                setPose(start, slerp(f.forward0, f.path.lookDirection(0.0), x), D0);
                if (f.phase == Phase::Plot && f.t >= kPlotSeconds) f.phase = Phase::Pause, f.t = 0;
                else if (f.phase == Phase::Pause && f.t >= kPauseSeconds) f.phase = Phase::Fly, f.t = 0;
                break;
            }
            case Phase::Fly: {
                // Position: steady in weighted tau (tw), eased in and out over the flight.
                // Speed falls out of the route's scale and pacing; see FlightPath.h.
                double x = std::min(f.t / f.flyDuration, 1.0);
                f.progress = smoothstep(0.0, 1.0, x);
                FlightPath::Sample here = f.path.atTw(f.progress * f.path.totalTw());
                f.tau = here.tau;
                const DVec3& eye = here.pos;
                if (dt > 0) f.speed = length(eye - this->eye()) / dt;
                const DVec3& star = f.path.star();
                // View: along the route 0.6 tau ahead, so the camera leans into curves.
                DVec3 look = f.path.lookDirection(f.tau);
                if (f.path.fliesBy()) {
                    // Gaze: turn the head to watch the companion go by, then back to the way
                    // ahead. Only while near the pass (gaussian in arc length), only as far as
                    // keeps the companion ~28 deg off centre (just inside the frame, vertical
                    // half-FOV is 30 deg), and let it go once it falls behind (75-110 deg off the
                    // way ahead), so the view never swings round to look backwards.
                    const DVec3 toB = normalize(f.path.flybyStar() - eye);
                    const double theta = std::acos(std::clamp(dot(look, toB), -1.0, 1.0));
                    double z = (here.s - f.path.flybyS()) / (1.5 * f.path.flybyScale());
                    double near = std::exp(-0.5 * z * z);
                    double release = 1.0 - smoothstep(75.0 * kPi / 180, 110.0 * kPi / 180, theta);
                    double turn = near * release * std::max(0.0, theta - 28.0 * kPi / 180);
                    if (theta > 1e-6) look = slerp(look, toB, turn / theta);
                }
                setPose(eye, look, length(star - eye));
                if (x >= 1.0) {  // arrived: orbit the star exactly
                    f.phase = Phase::None;
                    f.tau = f.path.totalTau();
                    current.target = goal.target = star;
                }
                break;
            }
            default: break;  // None; the reticle phases are handled in updateApproach
        }
        return;
    }
    if (f.routeOpacity > 0) f.routeOpacity = std::max(0.0, f.routeOpacity - dt / kFadeSeconds);
    if (f.reticleOpacity > 0) f.reticleOpacity = std::max(0.0, f.reticleOpacity - dt / kReticleFadeSeconds);

    double t = 1.0 - std::exp(-smoothing * dt);
    if (scope_.on) {  // turn about the eye: the target swings round it
        current.yaw = lerp(current.yaw, goal.yaw, t);
        current.pitch = lerp(current.pitch, goal.pitch, t);
        current.target = goal.target = scope_.eye - direction(current.yaw, current.pitch) * current.distance;
        goal.distance = current.distance;
        return;
    }
    current.target = lerp(current.target, goal.target, t);
    // Interpolate distance logarithmically so zooming feels uniform across scales.
    current.distance = std::exp(lerp(std::log(current.distance), std::log(goal.distance), t));
    current.yaw = lerp(current.yaw, goal.yaw, t);
    current.pitch = lerp(current.pitch, goal.pitch, t);
}

void OrbitCamera::orbit(double dYaw, double dPitch) {
    if (hold_.on) return;
    cancelFlight();
    goal.yaw += dYaw;
    goal.pitch = std::clamp(goal.pitch + dPitch, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::zoom(double factor) {
    cancelFlight();
    goal.distance = hold_.on ? std::clamp(goal.distance * factor, hold_.minDistance, hold_.maxDistance)
                             : std::clamp(goal.distance * factor, kMinDistance, kMaxDistance);
}

void OrbitCamera::pan(double right, double up) {
    if (hold_.on) return;
    cancelFlight();
    DVec3 f = -direction(goal.yaw, goal.pitch);
    DVec3 r = normalize(cross(f, kUp));
    DVec3 u = cross(r, f);
    goal.target += (r * right + u * up) * goal.distance;
}

void OrbitCamera::moveForward(double amount) {
    if (hold_.on) return;
    cancelFlight();
    goal.target += -direction(goal.yaw, goal.pitch) * (amount * goal.distance);
}

double OrbitCamera::exposureDistance() const {
    const Flight& f = flight_;
    if (f.phase == Phase::None) return current.distance;
    double x = f.phase == Phase::Fly || f.phase == Phase::Dive ? f.progress : 0.0;
    return std::exp(std::lerp(std::log(f.zoom0), std::log(f.zoom1), x));
}

DVec3 OrbitCamera::eye() const { return current.target + direction(current.yaw, current.pitch) * current.distance; }

DVec3 OrbitCamera::forward() const { return -direction(current.yaw, current.pitch); }

View OrbitCamera::makeView(uint32_t width, uint32_t height, float pixelScale) const {
    View v;
    v.eye = eye();
    v.width = width;
    v.height = height;
    v.pixelScale = pixelScale;
    v.fovY = float(fovY);
    v.photometryFovY = float(kNormalFov);
    float aspect = height > 0 ? float(width) / float(height) : 1.0f;
    // No depth buffer: near/far only clip. Keep near tiny so close stars are not lost.
    Mat4 proj = Mat4::perspective(float(fovY), aspect, 1e-14f, 1e7f);
    Mat4 view = Mat4::lookAt(Vec3{0, 0, 0}, Vec3(forward()), Vec3(kUp));
    v.forward = forward();
    v.right = normalize(cross(v.forward, kUp));
    v.up = cross(v.right, v.forward);
    v.viewProj = proj * view;
    return v;
}

}  // namespace sc
