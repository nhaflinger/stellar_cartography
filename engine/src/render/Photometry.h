#pragma once

// CPU mirror of the brightness model in shaders/Stars.metal (starVertex). Keep them in sync.

#include <algorithm>
#include <cmath>

namespace sc {

inline float apparentMagnitude(float absMag, float distPc) {
    return absMag + 5.0f * std::log10(std::max(distPc, 1e-14f)) - 5.0f;
}

// Flux relative to a star of magnitude magReference, times exposure.
inline float starFlux(float absMag, float distPc, float magReference, float exposure) {
    return std::pow(10.0f, -0.4f * (apparentMagnitude(absMag, distPc) - magReference)) * exposure;
}

inline float starPointSize(float flux, float sizeMin, float sizeMax) {
    return std::clamp(sizeMin * std::pow(flux, 0.25f), sizeMin, sizeMax);
}

}  // namespace sc
