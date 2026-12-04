"""Classes of exoplanets by size and temperature, so the engine can show (and later draw) each kind.

Size class, from the radius (R_earth); where only a mass is known, from a radius estimated with
the mass-radius relation of Chen & Kipping 2017 (ApJ 834:17; a minimum mass, msini, gives a
lower bound), flagged in radius_est_earth:
    sub-Earth      < 0.8         small rocky worlds (Mars, Mercury)
    Earth-size     0.8 - 1.25
    super-Earth    1.25 - 1.75   rocky, below the radius valley (Fulton et al. 2017)
    mini-Neptune   1.75 - 4      above the valley: a thick envelope of gas or water
    Neptune-size   4 - 8
    Saturn-size    8 - 12
    Jupiter-size   >= 12, or a mass of at least 0.3 Jupiter masses with no radius
    super-Jupiter  a mass of at least 2 Jupiter masses (whatever the radius)
Near the radius valley a measured density decides: a planet of 1.75 - 2.5 R_earth denser than
4.5 g/cm^3 is rocky (a super-Earth: 55 Cancri e), one of 1.25 - 1.75 R_earth less dense than
2.5 g/cm^3 has an envelope (a mini-Neptune).
Temperature class, from the equilibrium temperature (K); where the archives give none, from the
insolation S (T = 278.6 K * S^0.25), or from the star and orbit (T = T_star sqrt(R_star / 2a), the
orbit from Kepler's law if only the period is known), flagged in eq_temp_est_k. Zero albedo and
full heat redistribution, as the archives assume:
    ultra-hot >= 2000, hot 1000 - 2000, warm 350 - 1000, temperate 175 - 350, cold < 175
(the temperate band spans the habitable zone whichever albedo the archive assumed: Earth is 255 K
at its albedo, 279 K at zero).
The combined class names the kind of world: rocky planets hotter than 1000 K are lava worlds,
cold Neptunes are ice giants, hot Jupiters are hot Jupiters, and so on (planet_class).
"""

import math

import numpy as np
import pandas as pd

M_JUP_EARTH = 317.828
AU_PER_RSUN = 0.00465047

SIZE_EDGES = ((0.8, "sub-Earth"), (1.25, "Earth-size"), (1.75, "super-Earth"), (4.0, "mini-Neptune"),
              (8.0, "Neptune-size"), (12.0, "Saturn-size"), (math.inf, "Jupiter-size"))
TEMP_EDGES = ((175.0, "cold"), (350.0, "temperate"), (1000.0, "warm"), (2000.0, "hot"), (math.inf, "ultra-hot"))
ROCKY = {"sub-Earth": "small rocky world", "Earth-size": "Earth-size world", "super-Earth": "super-Earth"}
GIANT = {"Saturn-size": "Saturn", "Jupiter-size": "Jupiter", "super-Jupiter": "super-Jupiter"}

# Chen & Kipping 2017: R = C M^S on each branch (M in Earth masses), continuous at the joins.
_CK_S = (0.2790, 0.589, -0.044)
_CK_JOINS = (2.04, 0.414 * M_JUP_EARTH)


def _ck_constants() -> tuple[float, float, float]:
    c1 = 10 ** 0.00346
    c2 = c1 * _CK_JOINS[0] ** _CK_S[0] / _CK_JOINS[0] ** _CK_S[1]
    c3 = c2 * _CK_JOINS[1] ** _CK_S[1] / _CK_JOINS[1] ** _CK_S[2]
    return c1, c2, c3


_CK_C = _ck_constants()


def radius_from_mass(mass_earth: float) -> float:
    """The mean radius (R_earth) of a planet of this mass, by Chen & Kipping 2017."""
    if not mass_earth > 0:
        return math.nan
    k = 0 if mass_earth < _CK_JOINS[0] else 1 if mass_earth < _CK_JOINS[1] else 2
    return _CK_C[k] * mass_earth ** _CK_S[k]


def eq_temp_estimate(insol: float, teff: float, rstar: float, a_au: float, period_d: float, mstar: float) -> float:
    """Equilibrium temperature (K) from insolation, else from the star and orbit; NaN if neither."""
    if insol > 0:
        return 278.6 * insol ** 0.25
    if not (teff > 0 and rstar > 0):
        return math.nan
    if not a_au > 0 and period_d > 0 and mstar > 0:
        a_au = (mstar * (period_d / 365.25) ** 2) ** (1.0 / 3.0)
    return teff * math.sqrt(rstar * AU_PER_RSUN / (2.0 * a_au)) if a_au > 0 else math.nan


def size_class(radius: float, mass: float, density: float = math.nan) -> str:
    """The size class; density (g/cm^3, from a measured mass and radius) settles the valley."""
    if mass >= 2.0 * M_JUP_EARTH:
        return "super-Jupiter"
    if not radius > 0:
        return "Jupiter-size" if mass >= 0.3 * M_JUP_EARTH else ""
    if 1.75 <= radius < 2.5 and density >= 4.5:
        return "super-Earth"
    if 1.25 <= radius < 1.75 and density < 2.5:
        return "mini-Neptune"
    return next(name for edge, name in SIZE_EDGES if radius < edge)


def temp_class(t: float) -> str:
    return next(name for edge, name in TEMP_EDGES if t < edge) if t > 0 else ""


def planet_class(size: str, temp: str) -> str:
    """The kind of world from its size and temperature classes."""
    if not size:
        return ""
    if size in ROCKY:
        if temp in ("hot", "ultra-hot"):
            return "lava world"
        return f"{temp} {ROCKY[size]}" if temp else ROCKY[size]
    if size == "mini-Neptune":
        return f"{'hot' if temp == 'ultra-hot' else temp} mini-Neptune".strip()
    if size == "Neptune-size":
        if temp == "cold":
            return "ice giant"
        return f"{'hot' if temp == 'ultra-hot' else temp} Neptune".strip()
    return f"{temp} {GIANT[size]}".strip()


def classify(df: pd.DataFrame) -> pd.DataFrame:
    """Adds radius_est_earth, eq_temp_est_k, size_class, temp_class and planet_class."""
    out = df.copy()
    num = lambda c: pd.to_numeric(out[c], errors="coerce") if c in out else pd.Series(np.nan, index=out.index)  # noqa: E731
    radius, mass, teq = num("radius_earth"), num("mass_earth"), num("eq_temp_k")
    est_r = [radius_from_mass(m) if not r > 0 else math.nan for r, m in zip(radius, mass)]
    est_t = [eq_temp_estimate(*v) if not t > 0 else math.nan
             for t, *v in zip(teq, num("insol_earth"), num("host_teff_k"), num("host_radius_rsun"), num("a_au"),
                              num("period_d"), num("host_mass_msun"))]
    out["radius_est_earth"] = est_r
    out["eq_temp_est_k"] = est_t
    r_used = radius.where(radius > 0, out["radius_est_earth"])
    t_used = teq.where(teq > 0, out["eq_temp_est_k"])
    # Density only where both mass and radius are measured (not a minimum or estimated mass).
    measured = (out["mass_kind"].astype(str) == "mass") if "mass_kind" in out else pd.Series(False, index=out.index)
    density = num("density_gcc").where(measured & (radius > 0))
    sizes = [size_class(r, m, rho) for r, m, rho in zip(r_used, mass, density)]
    temps = [temp_class(t) for t in t_used]
    kind = out["kind"].astype(str) if "kind" in out else pd.Series("planet", index=out.index)
    is_planet = kind.str.endswith("planet")
    out["size_class"] = np.where(is_planet, sizes, "")
    out["temp_class"] = np.where(is_planet, temps, "")
    out["planet_class"] = [planet_class(s, t) if p else "" for s, t, p in zip(sizes, temps, is_planet)]
    return out
