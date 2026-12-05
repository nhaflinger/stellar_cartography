"""Gaia DR3's stars as points: every source brighter than G = MAG_LIMIT that the catalogue lacks.

The catalogue (HYG) is complete to about V = 8; the sky dome holds the summed light of everything
fainter than its cut. This layer is the stars in between, as points the engine draws like the
catalogue's own, so the Milky Way is made of stars rather than painted: the dome's cut rises to
MAG_LIMIT to match (sky.py), and no star's light is counted twice.

  duplicates:  a Gaia source that is a catalogue star is dropped: by its Gaia DR3 id (from SIMBAD's
               cross-identifiers, stars.simbad.tsv), else by position (within MATCH_ARCSEC, at a
               similar magnitude) for the catalogue stars SIMBAD gave no Gaia id;
  distance:    Bailer-Jones et al. (2021): the photogeometric distance, else the geometric one,
               else 1 / parallax when it is good to 20 %; a source with none of these (about 1 %)
               is placed at the median distance of the sources of its magnitude (flag 1), so its
               light is still there;
  brightness:  V from G and BP-RP (Riello et al. 2021), as the catalogue's; absolute from the
               distance (no extinction: as seen);
  colour:      a blackbody at the Teff from BP-RP (reddened: as seen).

Writes gaia_stars.scst (the stars.scst record format; spec in docs/data-format.md). The query runs
in 48 pieces (source_id ranges, one per HEALPix level-1 pixel), cached in data/raw/gaia_stars/.
"""

from pathlib import Path

import numpy as np
import pandas as pd

from .. import color
from ..coords import icrs_to_galactic_xyz
from ..export import RECORD_DTYPE, write_scst
from . import net, sky

MAG_LIMIT = 12.0
MATCH_ARCSEC = 10.0
ATTRIBUTION = ("Gaia stars: ESA Gaia DR3 (Gaia Collaboration, Vallenari et al. 2023), processed by the Gaia "
               "DPAC, licence CC BY-SA 3.0 IGO; distances from Bailer-Jones et al. 2021 (AJ 161, 147).")
COLUMNS = "source_id,ra,dec,parallax,parallax_over_error,phot_g_mean_mag,bp_rp,r_med_geo,r_med_photogeo"
FLAG_DISTANCE_ESTIMATED = 1


def _query(lo12: int, hi12: int) -> str:
    lo, hi = lo12 * sky.SOURCE_ID_PER_L12, hi12 * sky.SOURCE_ID_PER_L12
    return ("SELECT g.source_id, g.ra, g.dec, g.parallax, g.parallax_over_error, g.phot_g_mean_mag, g.bp_rp, "
            "d.r_med_geo, d.r_med_photogeo FROM gaiadr3.gaia_source AS g "
            "LEFT OUTER JOIN external.gaiaedr3_distance AS d ON g.source_id = d.source_id "
            f"WHERE g.phot_g_mean_mag < {MAG_LIMIT:g} AND g.source_id >= {lo} AND g.source_id < {hi}")


def _fetch_piece(name: str, lo12: int, hi12: int, refetch: bool) -> list[Path]:
    """One HEALPix range, cached; split in four if the archive times out on it."""
    raw = net.raw_dir("gaia_stars")
    path = raw / f"g{MAG_LIMIT:g}_{name}.csv"
    if not refetch and not path.exists() and any(raw.glob(f"{path.stem}-*.csv")):
        return [p for j in range(4) for p in _fetch_piece(f"{name}-{j}", lo12 + j * (hi12 - lo12) // 4,
                                                          lo12 + (j + 1) * (hi12 - lo12) // 4, refetch)]
    try:
        net.cached(path, lambda: net.get(sky.GAIA_TAP, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv",
                                                        "MAXREC": str(sky.MAXREC), "QUERY": _query(lo12, hi12)},
                                         timeout=300, attempts=2), refetch)
        with open(path) as f:
            ok = f.readline().strip() == COLUMNS
            rows = sum(1 for _ in f)
        if not ok:
            path.unlink()
            raise net.ServiceError(f"{path.name}: no data in the answer (timed out?)")
        if rows >= sky.MAXREC:
            path.unlink()
            raise RuntimeError(f"{path.name}: result truncated at {sky.MAXREC} rows")
        return [path]
    except net.ServiceError as e:
        if hi12 - lo12 < 4 or ("408" not in str(e) and "timed out" not in str(e).lower()):
            raise
        print(f"  {name}: timed out, splitting in four")
        step = (hi12 - lo12) // 4
        return [p for j in range(4) for p in _fetch_piece(f"{name}-{j}", lo12 + j * step, lo12 + (j + 1) * step, refetch)]


def fetch(refetch: bool) -> pd.DataFrame:
    paths = []
    for k in range(sky.L1_PIXELS):
        paths += _fetch_piece(f"{k:02d}", k * sky.L12_PER_L1, (k + 1) * sky.L12_PER_L1, refetch)
    t = pd.concat([pd.read_csv(p) for p in paths], ignore_index=True)
    return t.drop_duplicates("source_id")


def catalogue_matches(gaia: pd.DataFrame, ra, dec, mag, tol_arcsec: float = MATCH_ARCSEC,
                      mag_tol: float = 1.5) -> np.ndarray:
    """Row positions in `gaia` of the source nearest each catalogue star (ra, dec, mag) within
    tol_arcsec and mag_tol of its G; -1 where none."""
    order = np.argsort(gaia["dec"].to_numpy())
    gdec = gaia["dec"].to_numpy()[order]
    gra = gaia["ra"].to_numpy()[order]
    gmag = gaia["phot_g_mean_mag"].to_numpy()[order]
    tol = tol_arcsec / 3600.0
    out = np.full(len(ra), -1, dtype=np.int64)
    for i, (r, d, m) in enumerate(zip(ra, dec, mag)):
        if not (np.isfinite(r) and np.isfinite(d)):
            continue
        a, b = np.searchsorted(gdec, [d - tol, d + tol])
        if a == b:
            continue
        dra = ((gra[a:b] - r + 180.0) % 360.0 - 180.0) * np.cos(np.radians(d))
        sep = np.hypot(dra, gdec[a:b] - d)
        ok = (sep <= tol) & (~np.isfinite(m) | (np.abs(gmag[a:b] - m) <= mag_tol))
        if ok.any():
            j = np.nonzero(ok)[0][np.argmin(sep[ok])]
            out[i] = order[a + j]
    return out


def distances(t: pd.DataFrame) -> tuple[np.ndarray, np.ndarray]:
    """(distance in pc, estimated?) per source."""
    d = t["r_med_photogeo"].to_numpy(dtype=np.float64)
    d = np.where(np.isfinite(d), d, t["r_med_geo"].to_numpy(dtype=np.float64))
    plx, poe = t["parallax"].to_numpy(dtype=np.float64), t["parallax_over_error"].to_numpy(dtype=np.float64)
    d = np.where(np.isfinite(d) | ~(poe >= 5) | ~(plx > 0), d, 1000.0 / np.where(plx > 0, plx, np.nan))
    est = ~(np.isfinite(d) & (d > 0))
    if est.any():
        g = t["phot_g_mean_mag"].to_numpy()
        bins = np.floor(g * 2).astype(int)
        med = pd.Series(d[~est]).groupby(bins[~est]).median()
        fill = pd.Series(bins[est]).map(med).to_numpy(dtype=np.float64)
        d[est] = np.where(np.isfinite(fill), fill, np.nanmedian(d[~est]))
    return d, est


def make_records(t: pd.DataFrame) -> np.ndarray:
    """SCST records, ascending absolute magnitude."""
    d, est = distances(t)
    bprp = t["bp_rp"].to_numpy(dtype=np.float64)
    bprp = np.where(np.isfinite(bprp), bprp, 1.0)
    v = t["phot_g_mean_mag"].to_numpy(dtype=np.float64) - sky.g_minus_v(np.clip(bprp, -0.5, 5.0))
    xyz = icrs_to_galactic_xyz(t["ra"].to_numpy(), t["dec"].to_numpy(), d)
    rgb8 = color.linear_to_srgb8(color.teff_to_linear_rgb(sky.teff_from_bp_rp(bprp)))
    rec = np.zeros(len(t), dtype=RECORD_DTYPE)
    rec["x"], rec["y"], rec["z"] = xyz[:, 0], xyz[:, 1], xyz[:, 2]
    rec["abs_mag"] = v - 5.0 * np.log10(d) + 5.0
    rec["r"], rec["g"], rec["b"] = rgb8[:, 0], rgb8[:, 1], rgb8[:, 2]
    rec["flags"] = np.where(est, FLAG_DISTANCE_ESTIMATED, 0)
    return rec[np.argsort(rec["abs_mag"], kind="stable")]


def build(build_dir: Path, sim: pd.DataFrame, refetch: bool) -> dict:
    t = fetch(refetch)
    n_all = len(t)
    ids = set()
    if len(sim) and "gaia_dr3" in sim:
        ids = {int(s) for s in sim["gaia_dr3"].dropna()}
    by_id = t["source_id"].isin(ids).to_numpy()
    info = pd.read_csv(build_dir / "stars.info.tsv", sep="\t", usecols=["index", "app_mag", "ra_deg", "dec_deg"])
    have_id = set(sim.loc[sim["gaia_dr3"].notna(), "index"]) if len(sim) and "gaia_dr3" in sim else set()
    rest = info[~info["index"].isin(have_id)]
    m = catalogue_matches(t, rest["ra_deg"].to_numpy(), rest["dec_deg"].to_numpy(), rest["app_mag"].to_numpy())
    by_pos = np.zeros(len(t), bool)
    by_pos[m[m >= 0]] = True
    keep = t[~(by_id | by_pos)]
    rec = make_records(keep)
    write_scst(build_dir / "gaia_stars.scst", rec)
    stats = {"mag_limit_g": MAG_LIMIT, "sources": int(n_all), "dropped_as_catalogue_by_id": int(by_id.sum()),
             "dropped_as_catalogue_by_position": int((by_pos & ~by_id).sum()), "stars": int(len(rec)),
             "distance_estimated": int((rec["flags"] & FLAG_DISTANCE_ESTIMATED).astype(bool).sum()),
             "megabytes": round(len(rec) * RECORD_DTYPE.itemsize / 1e6, 1)}
    print(f"  {stats['stars']:,} Gaia stars (G < {MAG_LIMIT:g}) of {n_all:,}: {stats['dropped_as_catalogue_by_id']:,} "
          f"are catalogue stars by id, {stats['dropped_as_catalogue_by_position']:,} by position; "
          f"{stats['distance_estimated']:,} distances estimated; {stats['megabytes']} MB")
    return stats
