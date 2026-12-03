"""Multiplicity: Washington Double Star catalog (WDS) pairs and Sixth Orbit Catalog (ORB6) orbits.

A record belongs to a WDS system when SIMBAD lists a 'WDS J<key><component>' identifier for it.
Every pair measured in that system is attached to the record (a system's pairs describe its
neighbours too: AB, AC, Aa,Ab ...), with the record's own component letter, and the published
orbit where ORB6 has one. Separations in arcseconds are converted to AU with the record's
distance (projected separation for WDS pairs; true semi-major axis for orbits).

WDS lists every pair ever measured, including optical (chance-alignment) pairs; WDS note code
'U' (proper motions show the pair is not physical) is passed through as optical=1.
"""

import io
import re

import numpy as np
import pandas as pd

from . import net
from .records import unit_vectors

NAME = "wds"
ATTRIBUTION = ("Washington Double Star Catalog and Sixth Catalog of Orbits of Visual Binary Stars, "
               "U.S. Naval Observatory (Mason et al. 2001, AJ 122, 3466)")

WDS_COLUMNS = ["WDS", "Disc", "Comp", "Obs1", "Obs2", "Nobs", "pa2", "sep2", "mag1", "mag2", "SpType", "Notes"]


def read_asu_tsv(data: bytes) -> pd.DataFrame:
    """VizieR ASU TSV: '#' comments, a header row, a units row, a dashes row, then data."""
    lines = [ln for ln in data.decode("utf-8", "replace").splitlines() if ln and not ln.startswith("#")]
    dashes = next((i for i, ln in enumerate(lines) if ln.startswith("-")), None)
    if not lines or dashes is None:
        return pd.DataFrame()
    text = "\n".join([lines[0]] + [ln for ln in lines[dashes + 1:] if ln.strip()])
    df = pd.read_csv(io.StringIO(text), sep="\t", dtype=str, keep_default_na=False)
    return df.apply(lambda c: c.str.strip())


def fetch_wds(refetch: bool = False) -> pd.DataFrame:
    path = net.raw_dir(NAME) / "wds.tsv"
    params = {"-source": "B/wds/wds", "-out": ",".join(WDS_COLUMNS), "-out.max": "unlimited"}
    net.cached(path, lambda: net.first_working(net.VIZIER_ASU, lambda u: net.get(u, params)), refetch)
    return read_asu_tsv(path.read_bytes())


def _num(s: str) -> float:
    s = s.strip()
    try:
        return float(s)
    except ValueError:
        return np.nan


def parse_orb6(text: str) -> pd.DataFrame:
    """ORB6 orbits file (fixed width; format in orb6format.txt). Converted to years and arcsec."""
    rows = []
    for ln in text.splitlines():
        if len(ln) < 234 or not re.match(r"\d{6}\.\d{2}[+-]\d{6}", ln[:18]):
            continue
        p, pu = _num(ln[80:92]), ln[92:93]
        a, au = _num(ln[105:114]), ln[114:115]
        p_yr = p / 365.25 if pu == "d" else p * 100 if pu == "c" else p / 8766.0 if pu == "h" else p
        a_as = a / 1000 if au == "m" else a * 60 if au == "M" else a / 1e6 if au == "u" else a
        rows.append({
            "wds": ln[19:29].strip(),
            "disc": ln[30:44].strip(),
            "period_yr": p_yr,
            "a_arcsec": a_as,
            "incl_deg": _num(ln[125:133]),
            "node_deg": _num(ln[143:151]),
            "ecc": _num(ln[187:195]),
            "omega_deg": _num(ln[205:213]),
            "grade": int(ln[233]) if ln[233].isdigit() else None,
            "orbit_ref": ln[237:245].strip(),
        })
    return pd.DataFrame(rows)


def fetch_orb6(refetch: bool = False) -> pd.DataFrame:
    path = net.raw_dir(NAME) / "orb6orbits.txt"
    net.cached(path, lambda: net.first_working(net.ORB6_URLS, lambda u: net.get(u)), refetch)
    return parse_orb6(path.read_text("utf-8", "replace"))


def _pair_key(disc: str, comp: str) -> str:
    """'AGC   1' + 'AB' and ORB6 'AGC   1AB' -> 'AGC1'; components normalised ('' = AB)."""
    k = re.sub(r"\s+", "", disc + comp)
    m = re.match(r"^([A-Za-z]+\d+)(.*)$", k)
    disc_n, comp_n = (m.group(1), m.group(2)) if m else (k, "")
    comp_n = comp_n.replace(",", "")
    return disc_n + ("" if comp_n in ("", "AB") else comp_n)


def build(simbad: pd.DataFrame, refetch: bool = False) -> pd.DataFrame:
    """doubles.tsv rows: one per (record, WDS pair of its system)."""
    if simbad.empty or simbad["wds"].isna().all():
        return pd.DataFrame()
    members = simbad.loc[simbad["wds"].notna(), ["index", "wds", "wds_comp", "dist_pc"]]
    wds = fetch_wds(refetch)
    wds = wds[wds["WDS"].isin(set(members["wds"]))].copy()
    orb = fetch_orb6(refetch)
    orb = orb[orb["wds"].isin(set(members["wds"]))].copy()
    orb["key"] = [_pair_key(d, "") for d in orb["disc"]]
    orbits = {(w, k): r for w, k, r in zip(orb["wds"], orb["key"], orb.to_dict("records"))}

    wds["key"] = [_pair_key(d, c) for d, c in zip(wds["Disc"], wds["Comp"])]
    pairs = members.merge(wds, left_on="wds", right_on="WDS", how="inner")

    def f(col):
        return pd.to_numeric(pairs[col], errors="coerce")

    o = [orbits.get((w, k)) for w, k in zip(pairs["wds"], pairs["key"])]
    # One distance per system (its most luminous member: lowest record index), so every member
    # reports the same AU for the same pair.
    primary = members.sort_values("index").drop_duplicates("wds").set_index("wds")
    dist = pairs["wds"].map(primary["dist_pc"]).to_numpy(dtype=np.float64)
    sep = f("sep2").to_numpy(dtype=np.float64, copy=True)
    # WDS separations saturate at 999.9" (F6.2). For wider pairs (Proxima is 2.2 deg from
    # alpha Cen AB) use the positions of the two components when both are records.
    pos = {(w, c): (ra, de) for w, c, ra, de in
           zip(simbad["wds"], simbad["wds_comp"], simbad["ra_deg"], simbad["dec_deg"]) if isinstance(c, str)}
    for k in np.nonzero(sep >= 999.0)[0]:
        comp = pairs["Comp"].iloc[k] or "AB"
        if len(comp) == 2 and comp.isalpha():
            a, b = pos.get((pairs["wds"].iloc[k], comp[0])), pos.get((pairs["wds"].iloc[k], comp[1]))
            if a and b:
                ua, ub = unit_vectors([a[0], b[0]], [a[1], b[1]])
                sep[k] = np.degrees(np.arccos(np.clip(ua @ ub, -1, 1))) * 3600.0
            else:
                sep[k] = np.nan  # wider than the catalogue can say
    a_as = np.array([r["a_arcsec"] if r else np.nan for r in o])
    out = pd.DataFrame({
        "index": pairs["index"].astype(int),
        "wds": pairs["wds"],
        "self_comp": pairs["wds_comp"],
        "discoverer": pairs["Disc"].str.replace(r"\s+", " ", regex=True),
        "pair": pairs["Comp"].replace("", "AB"),
        "first_obs": f("Obs1"), "last_obs": f("Obs2"), "nobs": f("Nobs"),
        "pa_deg": f("pa2"),
        "sep_arcsec": np.round(sep, 2),
        "sep_au": np.round(sep * dist, 2),
        "mag1": f("mag1"), "mag2": f("mag2"),
        "sp_type": pairs["SpType"],
        "optical": pairs["Notes"].str.contains("U").astype(int),
        "period_yr": [r["period_yr"] if r else np.nan for r in o],
        "a_arcsec": a_as,
        "a_au": np.round(a_as * dist, 3),
        "ecc": [r["ecc"] if r else np.nan for r in o],
        "incl_deg": [r["incl_deg"] if r else np.nan for r in o],
        "node_deg": [r["node_deg"] if r else np.nan for r in o],
        "omega_deg": [r["omega_deg"] if r else np.nan for r in o],
        "orbit_grade": [r["grade"] if r else None for r in o],
        "orbit_ref": [r["orbit_ref"] if r else None for r in o],
    })
    return out.sort_values(["index", "sep_arcsec"], kind="stable").reset_index(drop=True)
