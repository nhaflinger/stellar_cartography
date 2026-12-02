#pragma once

#include <cstdint>

#include "data/StarCatalog.h"
#include "render/ResolvedStars.h"
#include "render/StarRenderer.h"
#include "render/View.h"

namespace sc {

constexpr uint32_t kNoStar = UINT32_MAX;

// The star under a click at (px, py) pixels, or kNoStar. A resolved disk under the cursor wins;
// otherwise the most prominent visible star near the cursor (brightness against distance).
uint32_t pickStar(const View& view, const data::StarCatalog& catalog, const StarRenderSettings& settings,
                  float magReferenceOffset, const ResolvedStars& resolved, float px, float py);

}  // namespace sc
