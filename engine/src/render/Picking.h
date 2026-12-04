#pragma once

#include <cstdint>
#include <functional>

#include "data/StarCatalog.h"
#include "render/ResolvedStars.h"
#include "render/StarRenderer.h"
#include "render/View.h"

namespace sc {

constexpr uint32_t kNoStar = UINT32_MAX;

// The star under a click at (px, py) pixels, or kNoStar. A resolved disk under the cursor wins;
// otherwise the most prominent visible star near the cursor (brightness against distance).
// position: full-precision positions (record -> parsecs), for records that move.
uint32_t pickStar(const View& view, const data::StarCatalog& catalog, const StarRenderSettings& settings,
                  float magReferenceOffset, const ResolvedStars& resolved, float px, float py,
                  const std::function<DVec3(uint32_t)>& position);

}  // namespace sc
