"""The canonical star table every source is converted into.

Positions are heliocentric Galactic Cartesian coordinates in parsecs:
  +X toward the Galactic centre (l=0, b=0)
  +Y in the direction of Galactic rotation (l=90, b=0)
  +Z toward the North Galactic Pole (b=+90)
"""

from enum import IntFlag

import pandas as pd


class StarFlags(IntFlag):
    NONE = 0
    NO_DISTANCE = 1 << 0      # no usable distance; x/y/z are NaN
    SUN = 1 << 1
    NAMED = 1 << 2            # has a proper name or Bayer/Flamsteed designation
    ESTIMATED_COLOR = 1 << 3  # teff came from spectral type or a default, not photometry
    VARIABLE = 1 << 4
    MULTIPLE = 1 << 5         # component of a multiple-star system


# column name -> pandas dtype
COLUMNS: dict[str, str] = {
    "source": "string",          # catalog the row came from, e.g. "hyg41", "gaiadr4"
    "source_id": "int64",        # id within that catalog
    "hip": "Int64",              # Hipparcos number (cross-match key)
    "hd": "Int64",
    "gaia_source_id": "Int64",
    "proper_name": "string",     # IAU proper name, e.g. "Sirius"
    "designation": "string",     # best catalogue designation, e.g. "α CMa", "HIP 70890"
    "constellation": "string",   # IAU 3-letter abbreviation
    "spectral_type": "string",
    "ra_deg": "float64",         # ICRS
    "dec_deg": "float64",
    "dist_pc": "float64",
    "x_pc": "float64",
    "y_pc": "float64",
    "z_pc": "float64",
    "app_mag": "float32",
    "mag_band": "string",        # "V" (Hipparcos/Johnson) or "G" (Gaia)
    "abs_mag": "float32",
    "color_index": "float32",
    "color_band": "string",      # "B-V" or "BP-RP"
    "teff_k": "float32",         # effective temperature used for display colour
    "flags": "int32",
}


def empty_table() -> pd.DataFrame:
    return pd.DataFrame({c: pd.Series(dtype=t) for c, t in COLUMNS.items()})


def conform(df: pd.DataFrame) -> pd.DataFrame:
    """Return df with exactly the canonical columns, in order, with canonical dtypes."""
    missing = [c for c in COLUMNS if c not in df.columns]
    for c in missing:
        df[c] = pd.Series(pd.NA, index=df.index, dtype=COLUMNS[c])
    return df[list(COLUMNS)].astype(COLUMNS)
