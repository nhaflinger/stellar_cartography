#include "render/Picking.h"

#include <cmath>

#include "render/Photometry.h"

namespace sc {

uint32_t pickStar(const View& view, const data::StarCatalog& cat, const StarRenderSettings& st, float magOffset,
                  const ResolvedStars& resolved, float px, float py, const std::function<DVec3(uint32_t)>& position) {
    // 1. Resolved disks: the nearest one whose disk contains the cursor.
    uint32_t best = kNoStar;
    double bestDist = INFINITY;
    for (const auto& e : resolved.entries()) {
        ScreenPoint p = projectToScreen(view, view.eye + e.rel);
        if (!p.visible) continue;
        float dx = p.x - px, dy = p.y - py;
        float r = std::max(e.diskPixels, 6.0f * view.pixelScale);
        if (dx * dx + dy * dy <= r * r && e.distancePc < bestDist) {
            best = e.index;
            bestDist = e.distancePc;
        }
    }
    if (best != kNoStar) return best;

    // 2. Point stars: favour bright stars, fall off with distance from the cursor.
    const float magRef = st.magReference + magOffset;
    const float reach = 10.0f * view.pixelScale;  // pick radius for faint stars
    const float maxReach = reach + 0.5f * st.pointSizeMax * view.pixelScale + 4.0f * view.pixelScale;
    const float W = float(view.width), H = float(view.height);
    double bestScore = 0;
    for (uint32_t i = 0; i < cat.stars.size(); ++i) {
        const auto& s = cat.stars[i];
        const bool hole = s.flags & data::StarFlag::BlackHole;  // dark, but named and pickable
        if (s.absMag > 90.0f && !hole) continue;  // hidden
        DVec3 rel = position(i) - view.eye;
        Vec4 c = view.viewProj * Vec4{float(rel.x), float(rel.y), float(rel.z), 1.0f};
        if (c.w <= 0) continue;
        float sx = (c.x / c.w * 0.5f + 0.5f) * W, sy = (0.5f - c.y / c.w * 0.5f) * H;
        float dx = sx - px, dy = sy - py;
        float d2 = dx * dx + dy * dy;
        if (d2 > maxReach * maxReach) continue;  // cheap reject before photometry
        float flux = hole ? 0.2f : starFlux(s.absMag, float(length(rel)), magRef, st.exposure);
        if (flux < st.fluxCutoff) continue;  // not drawn, so not clickable
        float radius = 0.5f * starPointSize(flux, st.pointSizeMin, st.pointSizeMax) * view.pixelScale;
        float rr = std::max(reach, radius + 4.0f * view.pixelScale);
        if (d2 > rr * rr) continue;
        if (resolved.occludes(rel, i)) continue;
        double score = std::pow(double(flux), 0.5) * std::exp(-2.0 * d2 / double(rr * rr));
        if (score > bestScore) {
            bestScore = score;
            best = i;
        }
    }
    return best;
}

}  // namespace sc
