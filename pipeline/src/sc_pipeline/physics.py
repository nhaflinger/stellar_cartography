"""Derived stellar physical parameters: bolometric luminosity and radius.

Estimates, good to tens of percent for most stars:
  M_bol = M_V + BC_V(Teff)          BC from Torres (2010), recalibrating Flower (1996)
  L/Lsun = 10^(-0.4 (M_bol - 4.74))
  R/Rsun = sqrt(L/Lsun) * (5772 K / Teff)^2      (Stefan-Boltzmann)
Checks: Sun 1.00 Rsun, Sirius A 1.73 (measured 1.71), Arcturus 26 (25.4).
Cool M dwarfs come out ~30% large. Gaia G-band magnitudes need a different BC (todo).
"""

import numpy as np

M_BOL_SUN = 4.74
TEFF_SUN = 5772.0
RSUN_PC = 2.25461e-8  # solar radius in parsecs

_BC_COOL = [-0.190537291496456e5, 0.155144866764412e5, -0.421278819301717e4, 0.381476328422343e3]
_BC_MID = [-0.370510203809015e5, 0.385672629965804e5, -0.150651486316025e5, 0.261724637119416e4,
           -0.170623810323864e3]
_BC_HOT = [-0.118115450538963e6, 0.137145973583929e6, -0.636233812100225e5, 0.147412923562646e5,
           -0.170587278406872e4, 0.788731721804990e2]


def _poly(coeffs, x):
    return sum(c * x ** i for i, c in enumerate(coeffs))


def bolometric_correction_v(teff) -> np.ndarray:
    """BC_V(Teff), Torres (2010). Teff clipped to 2500..50000 K."""
    x = np.log10(np.clip(np.asarray(teff, dtype=np.float64), 2500.0, 50000.0))
    return np.where(x < 3.70, _poly(_BC_COOL, x), np.where(x < 3.90, _poly(_BC_MID, x), _poly(_BC_HOT, x)))


def luminosity_lsun(abs_mag_v, teff) -> np.ndarray:
    m_bol = np.asarray(abs_mag_v, dtype=np.float64) + bolometric_correction_v(teff)
    return 10.0 ** (-0.4 * (m_bol - M_BOL_SUN))


def radius_rsun(lum_lsun, teff) -> np.ndarray:
    t = np.asarray(teff, dtype=np.float64)
    return np.sqrt(np.asarray(lum_lsun, dtype=np.float64)) * (TEFF_SUN / t) ** 2
