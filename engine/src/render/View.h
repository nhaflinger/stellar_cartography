#pragma once

#include <cstdint>

#include "core/Math.h"

namespace sc {

// One rendered view. Today: the window. Later the display cluster produces one View per
// projector (off-axis frustum from the projector's screen geometry), all sharing one eye.
struct View {
    DVec3 eye;            // camera position, parsecs (Galactic heliocentric)
    Mat4 viewProj;        // camera-relative: maps (world - eye) to clip space
    uint32_t width = 0;   // pixels
    uint32_t height = 0;
    float pixelScale = 1; // pixels per point (Retina = 2)
    float fovY = 1.0f;    // vertical field of view, radians
    // The field surface brightness is shown at: the normal view's, also in the scope, so the
    // nebulae and the Milky Way keep their surface brightness when magnified, as in an eyepiece
    // (star points keep their brightness too).
    float photometryFovY = 1.0f;
    DVec3 forward{1, 0, 0}, right{0, 1, 0}, up{0, 0, 1};  // camera basis (unit)
};

struct ScreenRect {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // pixels, origin top-left
    bool overlaps(const ScreenRect& o) const { return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
};

struct ScreenPoint {
    float x = 0, y = 0;    // pixels, origin top-left
    bool visible = false;  // in front of the camera and inside the viewport (plus margin)
};

inline ScreenPoint projectToScreen(const View& v, const DVec3& world, float marginFraction = 0.0f) {
    DVec3 rel = world - v.eye;
    Vec4 c = v.viewProj * Vec4{float(rel.x), float(rel.y), float(rel.z), 1.0f};
    ScreenPoint p;
    if (c.w <= 0) return p;
    float nx = c.x / c.w, ny = c.y / c.w;
    p.x = (nx * 0.5f + 0.5f) * float(v.width);
    p.y = (0.5f - ny * 0.5f) * float(v.height);
    float lim = 1.0f + marginFraction;
    p.visible = nx >= -lim && nx <= lim && ny >= -lim && ny <= lim;
    return p;
}

}  // namespace sc
