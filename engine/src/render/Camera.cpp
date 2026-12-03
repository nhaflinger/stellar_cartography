#include "render/Camera.h"

#include <cstdio>
#include <cstdlib>

namespace sc {

namespace {
constexpr double kMaxPitch = 1.553;  // just short of the poles: keeps lookAt well-defined
constexpr double kMinDistance = 1e-10;  // ~3 km: close enough to fly over a stellar surface
constexpr double kMaxDistance = 2e5;
const DVec3 kUp{0, 0, 1};

double smoothstep(double e0, double e1, double x) {
    double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

DVec3 direction(double yaw, double pitch) {
    return {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
}
}  // namespace

constexpr double kPlotSeconds = 2.5;   // route draws itself, the opening turn first
constexpr double kPauseSeconds = 1.0;  // then holds before departure
constexpr double kTurnRadius = 2.0 / 206264.8;  // opening turn: 2 AU, in parsecs
constexpr double kFadeSeconds = 1.2;   // route fades after arrival

static DVec3 slerp(const DVec3& a, const DVec3& b, double t) {
    double angle = std::acos(std::clamp(dot(a, b), -1.0, 1.0));
    if (angle < 1e-6) return b;
    double s = std::sin(angle);
    return a * (std::sin((1.0 - t) * angle) / s) + b * (std::sin(t * angle) / s);
}

void OrbitCamera::flyTo(const DVec3& star, double distance, const std::vector<double>& companions,
                        double targetRadius) {
    Flight& f = flight_;
    const double zoom0 = exposureDistance();  // before the flight state changes (may be mid-flight)
    const DVec3 eye0 = eye();
    const DVec3 fwd0 = forward();
    const double stop = std::clamp(distance, kMinDistance, kMaxDistance);
    const double fov = fovY;

    // Pace: slow down where a companion at separation C sweeps past (its angle atan(C/d) changes
    // fastest, x/(1+x^2) per e-fold with x = C/d, at d = C), while the target's disk grows through
    // ~0.6% of the view height (the point-to-sphere hand-over), and through the opening turn and a
    // little beyond it, so the turn is watched before the ship speeds away.
    const FlightPath& path = f.path;  // turnLength() is known before build() calls pace
    auto pace = [companions, targetRadius, fov, &path](double d, double s) {
        double sweep = 0;
        for (double C : companions) {
            double x = C / d;
            sweep = std::max(sweep, 2.0 * x / (1.0 + x * x));
        }
        double handoff = 0;
        if (targetRadius > 0) {
            double z = (std::log((targetRadius / d) / fov) - std::log(0.006)) / 0.9;
            handoff = std::exp(-0.5 * z * z);
        }
        double L = path.turnLength(), R = path.turnRadius();
        double turn = 1.0 - smoothstep(L, L + 3.0 * R, s);
        return 1.0 + 4.0 * sweep + 3.0 * handoff + 3.0 * turn;
    };

    if (length(star - eye0) <= 0) return;
    // Leave exactly along the current view, then sweep round onto the star. The view usually
    // points at what the camera orbits (often a star a few radii away): keep the turn well inside
    // that distance so the route swings away from it rather than through it.
    const double turnRadius = std::min(kTurnRadius, 0.3 * current.distance);
    f.path.build(eye0, fwd0, star, stop, turnRadius, pace);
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
    // Longer for deeper (or slowed) trips, within 3-12 s of flying.
    f.flyDuration = std::clamp(1.5 + 0.12 * f.path.totalTw(), 3.0, 12.0);
    if (std::getenv("SC_FRAME_LOG"))
        std::fprintf(stderr,
                     "route: length %.4g pc, turn %.3g AU (tau %.2f), tau %.3f, cruise %.3f, weighted %.3f, fly %.2f s, "
                     "samples %zu\n",
                     f.path.samples().back().s, f.path.turnLength() * 206264.8, f.turnTau, f.path.totalTau(),
                     f.path.cruiseTau(), f.path.totalTw(), f.flyDuration, f.path.samples().size());
    goal = current;
}

void OrbitCamera::cancelFlight() {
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
        // Reveal in tau, slowly through the opening turn (and a little past it), then out to
        // cruise, then the arrival.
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
                double x = std::min(f.t / f.flyDuration, 1.0);
                f.progress = smoothstep(0.0, 1.0, x);
                FlightPath::Sample here = f.path.atTw(f.progress * f.path.totalTw());
                f.tau = here.tau;
                const DVec3& eye = here.pos;
                if (dt > 0) f.speed = length(eye - this->eye()) / dt;
                const DVec3& star = f.path.star();
                setPose(eye, f.path.lookDirection(f.tau), length(star - eye));
                if (x >= 1.0) {  // arrived: orbit the star exactly
                    f.phase = Phase::None;
                    f.tau = f.path.totalTau();
                    current.target = goal.target = star;
                }
                break;
            }
            case Phase::None: break;
        }
        return;
    }
    if (f.routeOpacity > 0) f.routeOpacity = std::max(0.0, f.routeOpacity - dt / kFadeSeconds);

    double t = 1.0 - std::exp(-smoothing * dt);
    current.target = lerp(current.target, goal.target, t);
    // Interpolate distance logarithmically so zooming feels uniform across scales.
    current.distance = std::exp(lerp(std::log(current.distance), std::log(goal.distance), t));
    current.yaw = lerp(current.yaw, goal.yaw, t);
    current.pitch = lerp(current.pitch, goal.pitch, t);
}

void OrbitCamera::orbit(double dYaw, double dPitch) {
    cancelFlight();
    goal.yaw += dYaw;
    goal.pitch = std::clamp(goal.pitch + dPitch, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::zoom(double factor) {
    cancelFlight();
    goal.distance = std::clamp(goal.distance * factor, kMinDistance, kMaxDistance);
}

void OrbitCamera::pan(double right, double up) {
    cancelFlight();
    DVec3 f = -direction(goal.yaw, goal.pitch);
    DVec3 r = normalize(cross(f, kUp));
    DVec3 u = cross(r, f);
    goal.target += (r * right + u * up) * goal.distance;
}

void OrbitCamera::moveForward(double amount) {
    cancelFlight();
    goal.target += -direction(goal.yaw, goal.pitch) * (amount * goal.distance);
}

double OrbitCamera::exposureDistance() const {
    const Flight& f = flight_;
    if (f.phase == Phase::None) return current.distance;
    double x = f.phase == Phase::Fly ? f.progress : 0.0;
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
    float aspect = height > 0 ? float(width) / float(height) : 1.0f;
    // No depth buffer: near/far only clip. Keep near tiny so close stars are not lost.
    Mat4 proj = Mat4::perspective(float(fovY), aspect, 1e-13f, 1e7f);
    Mat4 view = Mat4::lookAt(Vec3{0, 0, 0}, Vec3(forward()), Vec3(kUp));
    v.viewProj = proj * view;
    return v;
}

}  // namespace sc
