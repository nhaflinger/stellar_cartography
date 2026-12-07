"""Distances for Gaia DR4's sources, for the star tree.

  parallax good to 20 %:  1 / parallax;
  else GSP-Phot:          DR4's photometric distance (distance_gspphot), where it has one;
  else the prior:         how far stars of the source's magnitude lie in its direction: a smooth
                          density from a random sample of DR3 with Bailer-Jones et al. (2021)
                          photogeometric distances (their Galaxy model and extinction map behind
                          them), times the source's own parallax likelihood. One distance is
                          drawn per source (fixed by its source_id), so faint stars spread along
                          the line of sight as the model says, not onto a shell;
  Magellanic Clouds:      sources in either Cloud's field are placed at its distance, spread
                          through its depth, unless a good parallax, or a parallax or proper
                          motion that rules membership out, says otherwise (no Milky Way prior
                          knows the Clouds).

Every source keeps its exact direction; only the depth of faint ones is a model.
"""

from pathlib import Path

import numpy as np
import pandas as pd

from . import net, sky

PRIOR_ROWS = 3_000_000          # random_index range of the DR3 sample (about 2.4 M with distances)
PRIOR_PIECE = 250_000
PRIOR_LEVEL = 4                 # HEALPix level of the prior's cells (3,072 directions)
G_EDGES = np.array([13.0, 14.0, 15.0, 16.0, 17.0, 18.0, 19.0, 20.0, 21.0])  # bins: <13, 13-14, ..., >=21
MAX_SAMPLES = 256               # per cell
MIN_SAMPLES = 40                # fewer: use the cell's parent direction (a coarser level)
LOG_D0, LOG_STEP, N_GRID = 0.5, 0.02, 240   # the prior's grid: log10 pc 0.5 .. 5.3 (3 pc .. 200 kpc)
MIN_BANDWIDTH = 0.03            # dex
GOOD_POE = 5.0

PM_ERR_G20 = 0.25               # mas/yr: DR4's typical proper-motion error at G = 20
CLOUD_TRUST_G = 20.0            # fainter, in the Clouds' fields: astrometry too unreliable to rule membership out

# Methods (the flag each record gets).
BY_PARALLAX, BY_GSPPHOT, BY_PRIOR, BY_CLOUD = 0, 1, 2, 3

# (name, ra, dec, field radius deg, distance pc, depth sigma pc, pmra, pmdec mas/yr, pm tolerance)
CLOUDS = [
    ("LMC", 80.894, -69.756, 9.0, 49_590.0, 1_000.0, 1.85, 0.30, 1.0),
    ("SMC", 13.187, -72.829, 5.0, 62_440.0, 3_000.0, 0.80, -1.21, 0.8),
]


def prior_sample(refetch: bool = False) -> pd.DataFrame:
    """DR3 sources with random_index < PRIOR_ROWS and a Bailer-Jones distance: (hpx, gbin, dist)."""
    raw = net.raw_dir("gaia_dr4")
    parts = []
    for lo in range(0, PRIOR_ROWS, PRIOR_PIECE):
        q = ("SELECT g.source_id, g.phot_g_mean_mag AS g, d.r_med_geo, d.r_med_photogeo "
             "FROM gaiadr3.gaia_source AS g JOIN external.gaiaedr3_distance AS d ON g.source_id = d.source_id "
             f"WHERE g.random_index >= {lo} AND g.random_index < {lo + PRIOR_PIECE}")
        path = net.cached(raw / f"prior_dr3_{lo // PRIOR_PIECE:02d}.csv",
                          lambda: net.get(sky.GAIA_TAP, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv",
                                                         "MAXREC": str(sky.MAXREC), "QUERY": q}, timeout=900),
                          refetch)
        parts.append(pd.read_csv(path))
    t = pd.concat(parts, ignore_index=True)
    d = t["r_med_photogeo"].where(t["r_med_photogeo"].notna(), t["r_med_geo"])
    t = t[d.notna() & t["g"].notna()]
    d = d[t.index]
    return pd.DataFrame({"hpx": healpix(t["source_id"].to_numpy(), PRIOR_LEVEL),
                         "gbin": np.searchsorted(G_EDGES, t["g"].to_numpy(), side="right"),
                         "dist": d.to_numpy(np.float32)})


def healpix(source_id: np.ndarray, level: int) -> np.ndarray:
    """The HEALPix nested index at level (<= 12) that Gaia's source_id encodes."""
    return (np.asarray(source_id, np.int64) // 2 ** 35) >> (2 * (12 - level))


class Prior:
    """Per (direction, magnitude bin): the density of distances, a kernel estimate on a fine grid
    in log distance (LOG_D0 + i * LOG_STEP) from up to MAX_SAMPLES DR3 distances, falling back to
    coarser directions where a cell is sparse. A smooth density, not the samples themselves: drawn
    from directly, a few dozen samples put every star of a cell on a few dozen shells round the
    Sun, and closely spaced samples piled stars into thin ones."""

    def __init__(self, sample: pd.DataFrame, rng_seed: int = 1):
        n_bins = len(G_EDGES) + 1
        self.n_bins = n_bins
        rng = np.random.default_rng(rng_seed)
        n_cells = 12 * 4 ** PRIOR_LEVEL * n_bins
        self.density = np.zeros((n_cells, N_GRID), np.float32)
        self.counts = np.zeros(n_cells, np.int32)
        # The Clouds' own stars would teach the prior that their fields are full of Milky Way
        # stars a few kpc away (Bailer-Jones' Galaxy model has no Clouds): leave them out.
        sample = sample[~np.isin(sample["hpx"].to_numpy(), cloud_cells())]
        dist = sample["dist"].to_numpy()
        by_level = {}
        for level in range(PRIOR_LEVEL, -1, -1):
            hp = sample["hpx"].to_numpy() >> (2 * (PRIOR_LEVEL - level))
            by_level[level] = pd.Series(dist).groupby(hp * n_bins + sample["gbin"].to_numpy()).indices
        grid = LOG_D0 + (np.arange(N_GRID) + 0.5) * LOG_STEP
        for cell in range(n_cells):
            hp, gb = divmod(cell, n_bins)
            for level in range(PRIOR_LEVEL, -1, -1):
                idx = by_level[level].get((hp >> (2 * (PRIOR_LEVEL - level))) * n_bins + gb)
                if idx is not None and (len(idx) >= MIN_SAMPLES or level == 0):
                    vals = dist[idx]
                    if len(vals) > MAX_SAMPLES:
                        vals = rng.choice(vals, MAX_SAMPLES, replace=False)
                    ld = np.log10(vals)
                    # Silverman's bandwidth (robust form), never narrower than MIN_BANDWIDTH.
                    iqr = np.subtract(*np.percentile(ld, [75, 25]))
                    h = max(MIN_BANDWIDTH, 0.9 * min(ld.std(), iqr / 1.34) * len(ld) ** -0.2)
                    k = np.exp(-0.5 * ((grid[:, None] - ld[None, :]) / h) ** 2).sum(axis=1)
                    self.density[cell] = k / k.sum()
                    self.counts[cell] = len(vals)
                    break

    def draw(self, cell: np.ndarray, parallax: np.ndarray, sigma: np.ndarray, u: np.ndarray) -> np.ndarray:
        """One distance per source from its posterior on the grid (the cell's density times the
        parallax likelihood, constant within a step): the inverse of its distribution at the
        uniform number u."""
        out = np.full(len(cell), np.nan, np.float32)
        d_grid = 10.0 ** (LOG_D0 + (np.arange(N_GRID) + 0.5) * LOG_STEP)
        order = np.argsort(cell, kind="stable")
        bounds = np.flatnonzero(np.diff(cell[order])) + 1
        for idx in np.split(order, bounds):
            c = cell[idx[0]]
            if self.counts[c] == 0:
                continue
            dens = self.density[c].astype(np.float64)
            for a in range(0, len(idx), 50_000):
                part = idx[a:a + 50_000]
                z = (parallax[part, None] - 1000.0 / d_grid[None, :]) / sigma[part, None]
                w = dens[None, :] * np.exp(-0.5 * np.where(np.isfinite(z), z * z, 0.0))
                cw = np.cumsum(w, axis=1)
                target = u[part] * cw[:, -1]
                k = np.minimum((cw < target[:, None]).sum(axis=1), N_GRID - 1)
                rows = np.arange(len(part))
                below = np.where(k > 0, cw[rows, np.maximum(k - 1, 0)], 0.0)
                q = np.clip((target - below) / np.maximum(w[rows, k], 1e-300), 0.0, 1.0)
                # Within the step the density runs linearly between the means with its neighbours
                # (a step function would leave faint shells where the density is steep): invert
                # a*x + (b - a)*x^2/2 = q*(a + b)/2 for x in [0, 1].
                wk = w[rows, k]
                a = 0.5 * (wk + w[rows, np.maximum(k - 1, 0)])
                b = 0.5 * (wk + w[rows, np.minimum(k + 1, N_GRID - 1)])
                slope = b - a
                with np.errstate(invalid="ignore", divide="ignore"):
                    x = (-a + np.sqrt(a * a + slope * q * (a + b))) / slope
                x = np.where(np.abs(slope) > 1e-9 * (a + b), x, q)
                frac = np.clip(np.nan_to_num(x, nan=0.5), 0.0, 1.0)
                out[part] = 10.0 ** (LOG_D0 + (k + frac) * LOG_STEP)
        return out


def cloud_cells() -> np.ndarray:
    """The prior's cells (level-PRIOR_LEVEL HEALPix, equatorial) that touch a Cloud's field."""
    nside = 2 ** PRIOR_LEVEL
    hit = set()
    for _, ra0, dec0, radius, *_ in CLOUDS:
        dec = np.radians(np.linspace(dec0 - radius, dec0 + radius, 200))
        ra = np.radians(np.linspace(ra0 - 3 * radius, ra0 + 3 * radius, 600))
        rr, dd = np.meshgrid(ra, dec)
        a0, d0 = np.radians(ra0), np.radians(dec0)
        inside = np.sin(d0) * np.sin(dd) + np.cos(d0) * np.cos(dd) * np.cos(rr - a0) > np.cos(np.radians(radius))
        hit.update(sky.ang2pix_nest(nside, 0.5 * np.pi - dd[inside], np.mod(rr[inside], 2 * np.pi)).tolist())
    return np.array(sorted(hit), np.int64)


def uniform(source_id: np.ndarray, salt: int) -> np.ndarray:
    """A fixed pseudo-random number in [0, 1) per source (a hash of its id)."""
    x = (np.asarray(source_id, np.uint64) * np.uint64(0x9E3779B97F4A7C15) + np.uint64(salt)) & np.uint64(2 ** 64 - 1)
    x ^= x >> np.uint64(31)
    x = (x * np.uint64(0xBF58476D1CE4E5B9)) & np.uint64(2 ** 64 - 1)
    x ^= x >> np.uint64(29)
    return (x >> np.uint64(11)).astype(np.float64) / float(2 ** 53)


def _normal(source_id: np.ndarray, salt: int = 11) -> np.ndarray:
    u1, u2 = uniform(source_id, salt), uniform(source_id, salt + 12)
    return np.sqrt(-2.0 * np.log(np.maximum(u1, 1e-12))) * np.cos(2 * np.pi * u2)


def distances(t: pd.DataFrame, prior: Prior) -> tuple[np.ndarray, np.ndarray]:
    """(distance pc, method) per source of a DR4 table (source_id, ra, dec, parallax,
    parallax_error, pmra, pmdec, phot_g_mean_mag, distance_gspphot)."""
    sid = t["source_id"].to_numpy()
    plx = t["parallax"].to_numpy(np.float64)
    sig = t["parallax_error"].to_numpy(np.float64)
    g = t["phot_g_mean_mag"].to_numpy(np.float64)
    gsp = t["distance_gspphot"].to_numpy(np.float64)
    d = np.full(len(t), np.nan)
    method = np.full(len(t), BY_PRIOR, np.uint8)
    good = (plx > 0) & (plx / sig >= GOOD_POE)
    d[good] = 1000.0 / plx[good]
    method[good] = BY_PARALLAX
    use_gsp = ~good & (gsp > 0)
    d[use_gsp] = gsp[use_gsp]
    method[use_gsp] = BY_GSPPHOT
    rest = ~good & ~use_gsp
    if rest.any():
        cell = healpix(sid[rest], PRIOR_LEVEL) * prior.n_bins + np.searchsorted(G_EDGES, g[rest], side="right")
        p = np.where(np.isfinite(plx[rest]), plx[rest], np.nan)
        s = np.where(np.isfinite(sig[rest]) & (sig[rest] > 0), sig[rest], np.inf)
        d[rest] = prior.draw(cell, p, s, uniform(sid[rest], 7))
    # The Magellanic Clouds: every source in their fields that the astrometry does not rule out.
    ra, dec = np.radians(t["ra"].to_numpy(np.float64)), np.radians(t["dec"].to_numpy(np.float64))
    pmra, pmdec = t["pmra"].to_numpy(np.float64), t["pmdec"].to_numpy(np.float64)
    for _, ra0, dec0, radius, dist, depth, pa0, pd0, tol in CLOUDS:
        a0, d0 = np.radians(ra0), np.radians(dec0)
        near = np.sin(d0) * np.sin(dec) + np.cos(d0) * np.cos(dec) * np.cos(ra - a0) > np.cos(np.radians(radius))
        if not near.any():
            continue
        # The Clouds' stars outnumber the Milky Way's in their fields by far, and most are too
        # faint for useful astrometry (or have none), so a source there is a member unless its
        # parallax or motion rules it out. Faint stars' motions are measured poorly (Gaia DR4:
        # about 0.25 mas/yr at G 20, growing 2.5 times per 2 magnitudes); fainter than
        # CLOUD_TRUST_G, in the Clouds' crowded fields, they are often far off (several mas/yr),
        # so there only a good parallax rules a star out (the Milky Way's are a percent or two of
        # the stars there).
        trusted = g < CLOUD_TRUST_G
        too_near = trusted & np.isfinite(plx) & (plx - 1000.0 / dist > 3.0 * sig + 0.05)
        pm_err = PM_ERR_G20 * 10 ** (0.2 * (g - 20.0))
        moves_wrong = trusted & np.isfinite(pmra) & (np.hypot(pmra - pa0, pmdec - pd0) > tol + 5.0 * pm_err)
        m = near & ~too_near & ~moves_wrong & ~good
        d[m] = dist + depth * _normal(sid[m])
        method[m] = BY_CLOUD
    return d, method
