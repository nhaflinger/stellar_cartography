"""The sky dome: the unresolved light of the stars the catalogue does not hold.

Gaia DR3 is summed in bins of Galactic longitude and latitude (0.2 deg), over every source
fainter than the catalogue's completeness limit (G >= 9 by default). The summed G, BP and RP
fluxes give each bin's surface brightness (V, mag/arcsec^2) and colour. The catalogue's own stars
are brighter than the cut, so no star is counted twice; a later Gaia point-cloud build raises the
cut and rebuilds this.

The Milky Way band, the bulge, the dust lanes (fewer stars behind dust), the Magellanic Clouds and
the bright part of M31 all come out of the star counts; nothing is painted.

Writes sky_dome.scsk (spec in docs/data-format.md). The query runs in 48 pieces (source_id ranges,
one per HEALPix level-1 pixel), each a few seconds on the Gaia archive, cached in data/raw/gaia_sky/.
"""

import struct
from pathlib import Path

import numpy as np
import pandas as pd

from .. import color
from . import net

GAIA_TAP = "https://gea.esac.esa.int/tap-server/tap/sync"
ATTRIBUTION = ("Sky dome: ESA Gaia DR3 (Gaia Collaboration, Vallenari et al. 2023), processed by the Gaia "
               "DPAC; summed in Galactic bins. Licence CC BY-SA 3.0 IGO.")

# Gaia DR3 photometric zero points (Riello et al. 2021), VEGAMAG.
ZP_G, ZP_BP, ZP_RP = 25.6874, 25.3385, 24.7479
SOURCE_ID_PER_L12 = 2 ** 35          # source_id = HEALPix level-12 nested index * 2^35 + ...
L1_PIXELS, L12_PER_L1 = 48, 4 ** 11
MAXREC = 1_000_000                   # rows per answer (the archive's default is 50,000)
MAG_ZERO = 20.0                      # a texel value of 1 is 20 mag/arcsec^2 (V)
MAGIC, VERSION, HEADER = b"SCSK", 1, 32


def _query(lo12: int, hi12: int, mag_min: float, bins_per_deg: int) -> str:
    """Bins of the sources in HEALPix level-12 pixels [lo12, hi12)."""
    lo, hi = lo12 * SOURCE_ID_PER_L12, hi12 * SOURCE_ID_PER_L12
    return (f"SELECT FLOOR(l*{bins_per_deg}) AS il, FLOOR((b+90)*{bins_per_deg}) AS ib, COUNT(*) AS n, "
            f"SUM(phot_g_mean_flux) AS g, SUM(phot_bp_mean_flux) AS bp, SUM(phot_rp_mean_flux) AS rp "
            f"FROM gaiadr3.gaia_source WHERE phot_g_mean_mag >= {mag_min:g} "
            f"AND source_id >= {lo} AND source_id < {hi} GROUP BY il, ib")


def _fetch_piece(name: str, lo12: int, hi12: int, mag_min: float, bins_per_deg: int, refetch: bool) -> list[Path]:
    """One HEALPix range, cached; a range the archive is slow on (dense fields: the bulge, the
    plane; a few seconds is usual) is split in four and fetched piece by piece."""
    path = net.raw_dir("gaia_sky") / f"g{mag_min:g}_b{bins_per_deg}_{name}.csv"
    q = _query(lo12, hi12, mag_min, bins_per_deg)
    split = hi12 - lo12 >= 4 and not path.exists() and (path.parent / f"{path.stem}-0.csv").exists() and not refetch
    try:
        if split:  # fetched in pieces before
            raise net.ServiceError("timed out before")
        net.cached(path, lambda: net.get(GAIA_TAP, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv",
                                                    "MAXREC": str(MAXREC), "QUERY": q}, timeout=120, attempts=1),
                   refetch)
        # The archive cuts a result off at its row limit without an error, and may answer a
        # slow query with an empty or error body: never take either as data.
        with open(path) as f:
            ok = f.readline().startswith("il,ib,n,g,bp,rp")
            rows = sum(1 for _ in f)
        if not ok:
            path.unlink()
            raise net.ServiceError(f"{path.name}: no data in the answer (timed out?)")
        if rows >= MAXREC:
            path.unlink()
            raise RuntimeError(f"{path.name}: result truncated at {MAXREC} rows")
        return [path]
    except net.ServiceError as e:
        if hi12 - lo12 < 4 or ("408" not in str(e) and "timed out" not in str(e).lower()):
            raise
        print(f"  {name}: timed out, splitting in four")
        step = (hi12 - lo12) // 4
        return [p for j in range(4)
                for p in _fetch_piece(f"{name}-{j}", lo12 + j * step, lo12 + (j + 1) * step, mag_min, bins_per_deg, refetch)]


def fetch(mag_min: float, bins_per_deg: int, refetch: bool) -> pd.DataFrame:
    paths = []
    for k in range(L1_PIXELS):
        paths += _fetch_piece(f"{k:02d}", k * L12_PER_L1, (k + 1) * L12_PER_L1, mag_min, bins_per_deg, refetch)
    t = pd.concat([pd.read_csv(p) for p in paths], ignore_index=True).fillna(0.0)
    # A bin straddles several source_id ranges: sum its pieces.
    return t.groupby(["il", "ib"], as_index=False)[["n", "g", "bp", "rp"]].sum()


def _blur(img: np.ndarray, sigma: float) -> np.ndarray:
    """Separable Gaussian, wrapping in longitude (axis 1), clamped in latitude (axis 0)."""
    r = int(np.ceil(3 * sigma))
    w = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    w /= w.sum()
    out = sum(wk * np.roll(img, s, axis=1) for s, wk in zip(range(-r, r + 1), w))
    pad = np.concatenate([np.repeat(out[:1], r, 0), out, np.repeat(out[-1:], r, 0)], axis=0)
    return sum(wk * pad[r + s: r + s + out.shape[0]] for s, wk in zip(range(-r, r + 1), w))


def teff_from_bp_rp(c) -> np.ndarray:
    """Gaia BP-RP -> Teff (K): Mucciarelli & Bellazzini 2020 (dwarfs), clipped to its range."""
    c = np.clip(c, 0.0, 3.0)
    return 5040.0 / (0.4929 + 0.5092 * c - 0.0353 * c * c)


def g_minus_v(c) -> np.ndarray:
    """Gaia DR3 G - V from BP-RP (Riello et al. 2021, table C.2)."""
    return -0.02704 + 0.01424 * c - 0.2156 * c ** 2 + 0.01426 * c ** 3


def make_dome(t: pd.DataFrame, bins_per_deg: int) -> tuple[np.ndarray, dict]:
    """(H, W, 4) float32, linear RGB with the brightest channel = 10^(-0.4 (S_V - MAG_ZERO)); row 0 is b = -90."""
    W, H = 360 * bins_per_deg, 180 * bins_per_deg
    g = np.zeros((H, W)); bp = np.zeros((H, W)); rp = np.zeros((H, W))
    il = t["il"].to_numpy(int) % W
    ib = np.clip(t["ib"].to_numpy(int), 0, H - 1)
    np.add.at(g, (ib, il), t["g"].to_numpy())
    np.add.at(bp, (ib, il), t["bp"].to_numpy())
    np.add.at(rp, (ib, il), t["rp"].to_numpy())

    # Smooth before taking colours, so sparse bins at high latitude borrow from their neighbours.
    g, bp, rp = (_blur(a, 0.8) for a in (g, bp, rp))
    with np.errstate(divide="ignore", invalid="ignore"):
        bprp = np.where((bp > 0) & (rp > 0), -2.5 * np.log10(bp / rp) + ZP_BP - ZP_RP, 1.0)
        bprp = np.nan_to_num(np.clip(bprp, 0.0, 3.0), nan=1.0)
        # V flux relative to a V = 0 star: G flux relative to G = 0, shifted by -(G - V).
        f_v = g * 10 ** (-0.4 * ZP_G) * 10 ** (0.4 * g_minus_v(bprp))
    # Each bin's solid angle (arcsec^2): dl * (sin b1 - sin b0).
    b_edges = np.radians(np.linspace(-90.0, 90.0, H + 1))
    omega = np.radians(1.0 / bins_per_deg) * np.diff(np.sin(b_edges)) * (180 / np.pi * 3600) ** 2
    sb_flux = f_v / omega[:, None]                       # V flux per arcsec^2, relative to V = 0
    lum = sb_flux * 10 ** (0.4 * MAG_ZERO)               # relative to MAG_ZERO mag/arcsec^2

    rgb_unit = color.teff_to_linear_rgb(teff_from_bp_rp(bprp.ravel())).reshape(H, W, 3)
    img = np.zeros((H, W, 4), np.float32)
    img[..., :3] = rgb_unit * lum[..., None]
    with np.errstate(divide="ignore"):
        sb = np.where(sb_flux > 0, -2.5 * np.log10(sb_flux), np.inf)
    stats = {"width": W, "height": H, "sources": int(t["n"].sum()),
             "sb_v_median": round(float(np.median(sb[np.isfinite(sb)])), 2),
             "sb_v_brightest": round(float(sb.min()), 2)}
    return img, stats


def write(path: Path, img: np.ndarray, mag_min: float) -> None:
    H, W, _ = img.shape
    header = struct.pack("<4sHHIIff8x", MAGIC, VERSION, HEADER, W, H, MAG_ZERO, mag_min)
    assert len(header) == HEADER
    tmp = path.with_suffix(".part")
    with open(tmp, "wb") as f:
        f.write(header)
        f.write(np.clip(img, 0, 60000).astype("<f2").tobytes())
    tmp.replace(path)


def build(build_dir: Path, refetch: bool, mag_min: float = 9.0, bins_per_deg: int = 5) -> dict:
    t = fetch(mag_min, bins_per_deg, refetch)
    img, stats = make_dome(t, bins_per_deg)
    write(build_dir / "sky_dome.scsk", img, mag_min)
    stats["mag_min_g"] = mag_min
    print(f"  sky dome {stats['width']}x{stats['height']}: {stats['sources']:,} Gaia sources, "
          f"median {stats['sb_v_median']} V mag/arcsec^2, brightest {stats['sb_v_brightest']}")
    return stats
