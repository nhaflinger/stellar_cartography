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

// Sprite diameter (same units as sizeMin / sizeMax). See SC_STAR_SIZE_GROWTH in ShaderShared.h.
inline float starPointSize(float flux, float sizeMin, float sizeMax) {
    float size = sizeMin * std::pow(std::max(flux, 0.0f), 0.25f);
    if (size <= sizeMax) return std::max(size, sizeMin);
    float capFlux = std::pow(sizeMax / sizeMin, 4.0f);  // flux at which size reaches sizeMax
    return std::min(sizeMax * std::pow(flux / capFlux, SC_STAR_SIZE_GROWTH), sizeMax * SC_STAR_SIZE_CEIL);
}

// Everything needed to work out a star's sprite size on the CPU (resolved-star hand-over).
struct SpriteModel {
    float magReference;  // including the auto-gain offset
    float exposure;
    float sizeMinPx, sizeMaxPx;
    float radiusPx(float absMag, float distPc) const {
        return 0.5f * starPointSize(starFlux(absMag, distPc, magReference, exposure), sizeMinPx, sizeMaxPx);
    }
};

}  // namespace sc
