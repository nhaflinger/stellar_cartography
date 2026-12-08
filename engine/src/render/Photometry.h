#pragma once

// CPU mirror of the brightness model in shaders/metal/Stars.metal (starVertex). Keep them in sync.

#include <algorithm>
#include <cmath>

#include "ShaderShared.h"

namespace sc {

inline float apparentMagnitude(float absMag, float distPc) {
    return absMag + 5.0f * std::log10(std::max(distPc, 1e-14f)) - 5.0f;
}

// Flux relative to a star of magnitude magReference, times exposure.
inline float starFlux(float absMag, float distPc, float magReference, float exposure) {
    return std::pow(10.0f, -0.4f * (apparentMagnitude(absMag, distPc) - magReference)) * exposure;
}

// Peak HDR intensity of a star's point: its flux, compressed logarithmically past SC_STAR_KNEE.
inline float starLight(float flux) {
    flux = std::max(flux, 0.0f);
    return flux <= SC_STAR_KNEE ? flux : SC_STAR_KNEE * (1.0f + std::log(flux / SC_STAR_KNEE));
}

// Total light of a star's point (peak x footprint): the point is a Gaussian exp(-6 r^2) over a
// disk of diameter sizePx, which holds peak x pi (sizePx/2)^2 / 6.
inline float starPointEnergy(float flux, float sizePx) {
    return starLight(flux) * 3.14159265f * 0.25f * sizePx * sizePx / 6.0f;
}

// Apparent size of a star including its glow, for picking and label placement only (the glow
// itself comes from the bloom pass): grows as flux^0.25, capped at sizeMax.
inline float starPointSize(float flux, float sizeMin, float sizeMax) {
    return std::clamp(sizeMin * std::pow(std::max(flux, 0.0f), 0.25f), sizeMin, sizeMax);
}

// What ResolvedStars needs to match a disk's light to its point's.
struct StarLightModel {
    float magReference;  // including the auto-gain offset
    float exposure;
    float pointSizePx;   // diameter of a star's point
    float energy(float absMag, float distPc) const {
        return starPointEnergy(starFlux(absMag, distPc, magReference, exposure), pointSizePx);
    }
};

}  // namespace sc
