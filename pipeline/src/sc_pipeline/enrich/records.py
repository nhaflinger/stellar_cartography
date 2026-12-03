"""The engine records of a build, with the catalogue identifiers used to cross-match them."""

import json
import re
from pathlib import Path

import numpy as np
import pandas as pd

from ..coords import radec_to_unit
from ..export import select_records
from ..sources import hyg

_GLIESE_RE = re.compile(r"^(?:Gl|GJ|NN|Wo)\s*([\d.]+)\s*([A-Za-z]*)$")


def load_records(build_dir: Path) -> pd.DataFrame:
    """Rows of the build in record order, with an 'index' column (= record index in stars.scst)."""
    table = pd.read_parquet(build_dir / "stars.parquet")
    manifest = json.loads((build_dir / "manifest.json").read_text())
    t = select_records(table, (manifest.get("filters") or {}).get("max_dist_pc"))
    t.insert(0, "index", np.arange(len(t)))
    # HR and Gliese numbers are not in the canonical table; take them from the raw HYG file.
    t["hr"] = pd.array([pd.NA] * len(t), dtype="Int64")
    t["gl"] = pd.array([pd.NA] * len(t), dtype="string")
    is_hyg = (t["source"] == hyg.NAME).to_numpy()
    if is_hyg.any() and hyg.raw_path().exists():
        raw = pd.read_csv(hyg.raw_path(), usecols=["id", "hr", "gl"], dtype={"hr": "Int64", "gl": "string"})
        raw = raw.set_index("id")
        ids = t.loc[is_hyg, "source_id"]
        t.loc[is_hyg, "hr"] = raw["hr"].reindex(ids).to_numpy()
        t.loc[is_hyg, "gl"] = raw["gl"].reindex(ids).to_numpy()
    return t


def gliese_ident(gl: str) -> str | None:
    """HYG 'Gl 559A' / 'GJ 1002' / 'NN 3001' -> SIMBAD 'GJ 559 A' / 'GJ 1002' / 'GJ 3001'."""
    m = _GLIESE_RE.match(gl.strip()) if isinstance(gl, str) else None
    if not m:
        return None
    return f"GJ {m.group(1)}" + (f" {m.group(2).upper()}" if m.group(2) else "")


def identifiers(t: pd.DataFrame) -> pd.DataFrame:
    """(index, ident, prio) rows: every SIMBAD spelling of each record's catalogue numbers.

    SIMBAD pads some catalogues: HD to 6 digits ('HD  48915'), HR to 5 ('HR  2491').
    Lower prio wins when several identifiers of one record resolve.
    """
    rows: list[tuple[int, str, int]] = []
    for r in t[["index", "hip", "hd", "hr", "gl"]].itertuples(index=False):
        i = int(r.index)
        if pd.notna(r.hip):
            rows.append((i, f"HIP {int(r.hip)}", 0))
        if pd.notna(r.gl) and (g := gliese_ident(r.gl)):
            # A component-specific GJ name ('GJ 559 A') picks the right star of a pair better
            # than a HD number shared by the pair.
            rows.append((i, g, 1 if g[-1].isalpha() else 3))
        if pd.notna(r.hd):
            rows.append((i, f"HD {int(r.hd):>6}", 2))
        if pd.notna(r.hr):
            rows.append((i, f"HR {int(r.hr):>5}", 2))
    return pd.DataFrame(rows, columns=["index", "ident", "prio"])


def unit_vectors(ra_deg, dec_deg) -> np.ndarray:
    return radec_to_unit(np.asarray(ra_deg, dtype=np.float64), np.asarray(dec_deg, dtype=np.float64))


def match_positions(rec_ra, rec_dec, rec_dist, ra, dec, dist, tol_arcsec, dist_tol=0.25) -> np.ndarray:
    """For each target (ra, dec, dist), the index of the closest record within tol_arcsec (per
    target) whose distance agrees within dist_tol (fractional; skipped when either is unknown),
    or -1. Brute force in chunks: fine for thousands of targets against ~10^5 records."""
    R = unit_vectors(rec_ra, rec_dec)
    T = unit_vectors(ra, dec)
    rec_dist = np.asarray(rec_dist, dtype=np.float64)
    dist = np.asarray(dist, dtype=np.float64)
    tol = np.radians(np.asarray(tol_arcsec, dtype=np.float64) / 3600.0) * np.ones(len(T))
    out = np.full(len(T), -1, dtype=np.int64)
    ok_r = np.isfinite(R).all(axis=1)
    for s in range(0, len(T), 512):
        cosang = T[s:s + 512] @ R.T
        cosang[:, ~ok_r] = -2
        for k in range(cosang.shape[0]):
            j = s + k
            if not np.isfinite(T[j]).all():
                continue
            cand = np.nonzero(cosang[k] >= np.cos(tol[j]))[0]
            if len(cand) == 0:
                continue
            if np.isfinite(dist[j]) and dist[j] > 0:
                d = rec_dist[cand]
                good = ~np.isfinite(d) | (np.abs(d - dist[j]) <= dist_tol * dist[j])
                cand = cand[good]
                if len(cand) == 0:
                    continue
            out[j] = cand[np.argmax(cosang[k, cand])]
    return out
