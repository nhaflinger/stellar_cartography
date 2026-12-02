#include "render/Camera.h"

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

void OrbitCamera::flyTo(const DVec3& star, double distance, const std::vector<double>& companions,
                        double targetRadius) {
    Flight& f = flight_;
    DVec3 eye0 = eye();
    DVec3 toEye = eye0 - star;
    double d0 = length(toEye);
    if (d0 <= 0) return;
    f.active = true;
    f.t = 0;
    f.star = star;
    f.approach = toEye * (1.0 / d0);
    f.logD0 = std::log(d0);
    f.logD1 = std::log(std::clamp(distance, kMinDistance, kMaxDistance));
    f.forward0 = forward();
    f.forward1 = -f.approach;
    f.turnAngle = std::acos(std::clamp(dot(f.forward0, f.forward1), -1.0, 1.0));
    // Approach pace along log distance: uniform, except slowed around each companion's
    // separation D. Its angle from the target, atan(D/d), changes by x/(1+x^2) per e-fold of
    // distance (x = D/d), peaking at d = D; slow down in proportion, up to 5x.
    constexpr int n = 256;
    f.time.assign(n, 0.0);
    auto pace = [&](double logD) {
        double d = std::exp(logD), sweep = 0;
        for (double D : companions) {
            double x = D / d;
            sweep = std::max(sweep, 2.0 * x / (1.0 + x * x));
        }
        // Disk size as a fraction of the view height; the hand-over is centred near 0.6%
        // (~10 px on a 1800 px tall view), spanning about an e-fold either side.
        double handoff = 0;
        if (targetRadius > 0) {
            double z = (std::log((targetRadius / d) / fovY) - std::log(0.006)) / 0.9;
            handoff = std::exp(-0.5 * z * z);
        }
        return 1.0 + 4.0 * sweep + 3.0 * handoff;
    };
    const double step = (f.logD1 - f.logD0) / (n - 1);
    for (int i = 1; i < n; ++i)
        f.time[i] = f.time[i - 1] + 0.5 * (pace(f.logD0 + step * (i - 1)) + pace(f.logD0 + step * i)) * std::fabs(step);
    // Longer for bigger turns and deeper (or slowed) approaches, within 1.5-7 s.
    f.duration = std::clamp(1.0 + 0.12 * f.time.back() + 0.5 * f.turnAngle, 1.5, 7.0);
}

void OrbitCamera::update(double dt) {
    if (flight_.active) {
        Flight& f = flight_;
        f.t += dt;
        double x = std::min(f.t / f.duration, 1.0);
        // Turn to face the star in the first part; fly in along the straight line, overlapping
        // the turn, easing in and out in log distance (uniform feel across scales).
        double turn = smoothstep(0.0, 0.45, x);
        double move = smoothstep(0.1, 1.0, x);
        // Map eased approach time back to log distance through the pace table.
        double want = move * f.time.back();
        auto it = std::lower_bound(f.time.begin(), f.time.end(), want);
        size_t i = std::clamp<size_t>(size_t(it - f.time.begin()), 1, f.time.size() - 1);
        double t0 = f.time[i - 1], t1 = f.time[i];
        double frac = t1 > t0 ? (want - t0) / (t1 - t0) : 0.0;
        double u = (double(i - 1) + frac) / double(f.time.size() - 1);
        double d = std::exp(lerp(f.logD0, f.logD1, u));
        DVec3 eye = f.star + f.approach * d;

        // Spherical interpolation of the view direction.
        DVec3 fwd = f.forward1;
        if (f.turnAngle > 1e-6) {
            double sa = std::sin(f.turnAngle);
            fwd = f.forward0 * (std::sin((1.0 - turn) * f.turnAngle) / sa) +
                  f.forward1 * (std::sin(turn * f.turnAngle) / sa);
        }
        // Express as orbit state: looking along fwd from eye, at a point as far away as the star.
        DVec3 dir = -normalize(fwd);
        current.yaw = std::atan2(dir.y, dir.x);
        current.pitch = std::clamp(std::asin(std::clamp(dir.z, -1.0, 1.0)), -kMaxPitch, kMaxPitch);
        current.distance = d;
        current.target = eye - direction(current.yaw, current.pitch) * d;
        if (x >= 1.0) {  // land exactly, orbiting the star
            f.active = false;
            current.target = f.star;
        }
        goal = current;
        return;
    }
    double t = 1.0 - std::exp(-smoothing * dt);
    current.target = lerp(current.target, goal.target, t);
    // Interpolate distance logarithmically so zooming feels uniform across scales.
    current.distance = std::exp(lerp(std::log(current.distance), std::log(goal.distance), t));
    current.yaw = lerp(current.yaw, goal.yaw, t);
    current.pitch = lerp(current.pitch, goal.pitch, t);
}

void OrbitCamera::orbit(double dYaw, double dPitch) {
    flight_.active = false;
    goal.yaw += dYaw;
    goal.pitch = std::clamp(goal.pitch + dPitch, -kMaxPitch, kMaxPitch);
}

void OrbitCamera::zoom(double factor) {
    flight_.active = false;
    goal.distance = std::clamp(goal.distance * factor, kMinDistance, kMaxDistance);
}

void OrbitCamera::pan(double right, double up) {
    flight_.active = false;
    DVec3 f = -direction(goal.yaw, goal.pitch);
    DVec3 r = normalize(cross(f, kUp));
    DVec3 u = cross(r, f);
    goal.target += (r * right + u * up) * goal.distance;
}

void OrbitCamera::moveForward(double amount) {
    flight_.active = false;
    goal.target += -direction(goal.yaw, goal.pitch) * (amount * goal.distance);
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
