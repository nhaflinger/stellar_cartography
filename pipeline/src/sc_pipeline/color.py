"""Star colour: photometric colour index -> effective temperature -> display RGB.

RGB is the chromaticity of a Planck blackbody at Teff, computed with the CIE 1931 2-degree
colour-matching functions (analytic multi-lobe Gaussian fit of Wyman, Sloan & Shirley 2013)
and converted to linear sRGB (D65 white). Intensity is normalised away: the engine
derives brightness from magnitude, the colour only carries hue.
"""

import numpy as np

# ---- colour index -> Teff -------------------------------------------------------------


def teff_from_bv(bv) -> np.ndarray:
    """Johnson B-V -> Teff (K). Ballesteros (2012), blackbody-based; good for ~ -0.4..2.0."""
    bv = np.clip(np.asarray(bv, dtype=np.float64), -0.4, 2.0)
    return 4600.0 * (1.0 / (0.92 * bv + 1.7) + 1.0 / (0.92 * bv + 0.62))


# Representative dwarf temperatures by spectral class, used when no colour index exists.
_SPECTRAL_TEFF = {"O": 35000, "B": 15000, "A": 8800, "F": 6700, "G": 5600, "K": 4400, "M": 3300,
                  "L": 2000, "T": 1200, "W": 50000, "C": 3000, "S": 3200, "N": 3000, "R": 4500}


def teff_from_spectral_type(spect) -> float:
    """Spectral type string (e.g. 'K3V', 'DA2') -> rough Teff, or NaN if unknown."""
    if not isinstance(spect, str) or not spect:
        return float("nan")
    s = spect.strip().upper()
    if s.startswith("D"):  # white dwarfs
        return 15000.0
    for ch in s:
        if ch in _SPECTRAL_TEFF:
            return float(_SPECTRAL_TEFF[ch])
        if ch.isalpha():
            break
    return float("nan")


# ---- Teff -> RGB ----------------------------------------------------------------------


def _g(lam, mu, s1, s2):
    s = np.where(lam < mu, s1, s2)
    return np.exp(-0.5 * ((lam - mu) / s) ** 2)


def _cie_cmf(lam_nm):
    x = 1.056 * _g(lam_nm, 599.8, 37.9, 31.0) + 0.362 * _g(lam_nm, 442.0, 16.0, 26.7) \
        - 0.065 * _g(lam_nm, 501.1, 20.4, 26.2)
    y = 0.821 * _g(lam_nm, 568.8, 46.9, 40.5) + 0.286 * _g(lam_nm, 530.9, 16.3, 31.1)
    z = 1.217 * _g(lam_nm, 437.0, 11.8, 36.0) + 0.681 * _g(lam_nm, 459.0, 26.0, 13.8)
    return x, y, z


_XYZ_TO_LINEAR_SRGB = np.array(
    [
        [3.2404542, -1.5371385, -0.4985314],
        [-0.9692660, 1.8760108, 0.0415560],
        [0.0556434, -0.2040259, 1.0572252],
    ]
)

_LAM = np.arange(380.0, 781.0, 5.0)
_CMF = np.stack(_cie_cmf(_LAM), axis=0)  # (3, L)
_C2_NM_K = 1.438776877e7  # second radiation constant hc/k in nm*K


def teff_to_linear_rgb(teff) -> np.ndarray:
    """Teff (K) -> (N, 3) linear sRGB with the brightest channel normalised to 1."""
    t = np.clip(np.atleast_1d(np.asarray(teff, dtype=np.float64)), 1000.0, 60000.0)
    # Planck spectral radiance up to a constant, (N, L)
    x = _C2_NM_K / (_LAM[None, :] * t[:, None])
    planck = _LAM[None, :] ** -5 / np.expm1(x)
    xyz = planck @ _CMF.T                    # (N, 3)
    rgb = xyz @ _XYZ_TO_LINEAR_SRGB.T
    rgb = np.clip(rgb, 0.0, None)            # out-of-gamut reds/blues: clip negatives
    return rgb / rgb.max(axis=1, keepdims=True)


def linear_to_srgb8(rgb) -> np.ndarray:
    """Linear [0,1] -> gamma-encoded sRGB uint8 (better precision in 8 bits than linear)."""
    c = np.clip(np.asarray(rgb, dtype=np.float64), 0.0, 1.0)
    s = np.where(c <= 0.0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - 0.055)
    return np.round(s * 255.0).astype(np.uint8)
