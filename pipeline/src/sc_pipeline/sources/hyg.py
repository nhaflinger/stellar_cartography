"""HYG v4.1 (Hipparcos + Yale Bright Star + Gliese), by David Nash / astronexus.

https://github.com/astronexus/HYG-Database — CC BY-SA 4.0. Products derived from it
must carry attribution and the same licence.
"""

import re
import urllib.request
from pathlib import Path

import numpy as np
import pandas as pd

from .. import data_dir
from ..color import teff_from_bv, teff_from_spectral_type
from ..coords import icrs_to_galactic_xyz
from ..schema import StarFlags, conform

NAME = "hyg41"
URL = "https://raw.githubusercontent.com/astronexus/HYG-Database/main/hyg/CURRENT/hygdata_v41.csv"
ATTRIBUTION = "HYG Database v4.1, astronexus (David Nash), CC BY-SA 4.0"
NO_DISTANCE_PC = 100000.0  # HYG's sentinel for missing / non-positive parallax

GREEK = {
    "Alp": "α", "Bet": "β", "Gam": "γ", "Del": "δ", "Eps": "ε", "Zet": "ζ", "Eta": "η",
    "The": "θ", "Iot": "ι", "Kap": "κ", "Lam": "λ", "Mu": "μ", "Nu": "ν", "Xi": "ξ",
    "Omi": "ο", "Pi": "π", "Rho": "ρ", "Sig": "σ", "Tau": "τ", "Ups": "υ", "Phi": "φ",
    "Chi": "χ", "Psi": "ψ", "Ome": "ω",
}
SUPERSCRIPT = str.maketrans("0123456789", "⁰¹²³⁴⁵⁶⁷⁸⁹")
_BAYER_RE = re.compile(r"^([A-Za-z]+)-?(\d*)$")


def raw_path() -> Path:
    return data_dir() / "raw" / "hyg" / "hygdata_v41.csv"


def fetch(force: bool = False) -> Path:
    path = raw_path()
    if path.exists() and not force:
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".part")
    print(f"downloading {URL}")
    urllib.request.urlretrieve(URL, tmp)
    tmp.replace(path)
    return path


def _bayer(bayer: str, con: str) -> str | None:
    m = _BAYER_RE.match(bayer or "")
    if not m or m.group(1) not in GREEK or not con:
        return None
    return f"{GREEK[m.group(1)]}{m.group(2).translate(SUPERSCRIPT)} {con}"


def _designation(row) -> str | None:
    if b := _bayer(row.bayer, row.con):
        return b
    if row.flam and row.con:
        return f"{row.flam} {row.con}"
    for prefix, val in (("HIP", row.hip), ("HD", row.hd), ("HR", row.hr)):
        if pd.notna(val):
            return f"{prefix} {int(val)}"
    if row.gl:
        return row.gl
    return None


def load(path: Path | None = None) -> pd.DataFrame:
    """Read HYG and convert it to the canonical star table."""
    path = path or fetch()
    str_cols = ["proper", "bayer", "flam", "con", "gl", "bf", "spect", "var", "base"]
    raw = pd.read_csv(
        path,
        dtype={c: "string" for c in str_cols} | {"hip": "Int64", "hd": "Int64", "hr": "Int64"},
        keep_default_na=False,
        na_values={"hip": [""], "hd": [""], "hr": [""], "ci": [""], "absmag": [""], "mag": [""]},
    )
    for c in str_cols:
        raw[c] = raw[c].fillna("")

    out = pd.DataFrame(index=raw.index)
    out["source"] = NAME
    out["source_id"] = raw["id"].astype("int64")
    out["hip"] = raw["hip"]
    out["hd"] = raw["hd"]
    out["proper_name"] = raw["proper"].replace("", pd.NA)
    out["constellation"] = raw["con"].replace("", pd.NA)
    out["spectral_type"] = raw["spect"].replace("", pd.NA)
    out["designation"] = [_designation(r) for r in raw.itertuples(index=False)]

    out["ra_deg"] = raw["ra"] * 15.0  # HYG RA is in hours
    out["dec_deg"] = raw["dec"]

    is_sun = raw["id"] == 0
    no_dist = (raw["dist"] >= NO_DISTANCE_PC) | (raw["dist"] <= 0)
    no_dist &= ~is_sun
    dist = raw["dist"].where(~no_dist).astype("float64")
    dist[is_sun] = 0.0
    out["dist_pc"] = dist
    xyz = icrs_to_galactic_xyz(out["ra_deg"], out["dec_deg"], dist.fillna(np.nan))
    out["x_pc"], out["y_pc"], out["z_pc"] = xyz[:, 0], xyz[:, 1], xyz[:, 2]

    out["app_mag"] = raw["mag"]
    out["mag_band"] = "V"
    out["abs_mag"] = raw["absmag"].where(~no_dist)
    out["color_index"] = raw["ci"]
    out["color_band"] = "B-V"

    no_ci = raw["ci"].isna().to_numpy()
    teff = teff_from_bv(raw["ci"].fillna(0.0).to_numpy(dtype=np.float64))
    teff[no_ci] = [teff_from_spectral_type(s) for s in raw.loc[no_ci, "spect"]]
    estimated = no_ci
    teff[np.isnan(teff)] = 5800.0
    out["teff_k"] = teff

    flags = np.zeros(len(raw), dtype=np.int32)
    flags |= np.where(no_dist, StarFlags.NO_DISTANCE, 0)
    flags |= np.where(is_sun, StarFlags.SUN, 0)
    named = (raw["proper"] != "") | (raw["bayer"] != "") | (raw["flam"] != "")
    flags |= np.where(named, StarFlags.NAMED, 0)
    flags |= np.where(estimated, StarFlags.ESTIMATED_COLOR, 0)
    flags |= np.where(raw["var"] != "", StarFlags.VARIABLE, 0)
    multiple = (raw["base"] != "") | (raw["comp_primary"] != raw["id"])
    flags |= np.where(multiple, StarFlags.MULTIPLE, 0)
    out["flags"] = flags

    return conform(out)
