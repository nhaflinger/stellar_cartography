"""The sky dome: the unresolved light of the stars the catalogue does not hold.

Gaia DR3 is summed in bins of Galactic longitude and latitude (0.2 deg), over every source
fainter than the catalogue's completeness limit (G >= 9 by default). The summed G, BP and RP
fluxes give each bin's surface brightness (V, mag/arcsec^2) and colour. The catalogue's own stars
are brighter than the cut, so no star is counted twice; a later Gaia point-cloud build raises the
cut and rebuilds this.

The Milky Way band, the bulge, the dust lanes (fewer stars behind dust), the Magellanic Clouds and
the bright part of M31 all come out of the star counts; nothing is painted.

Glowing hydrogen: Finkbeiner's (2003) composite all-sky H-alpha map (WHAM, VTSS, SHASSA; stars
removed, 6' resolution) adds the emission nebulae's glow, at its true brightness to the eye (one
Rayleigh is about 32 mag/arcsec^2), coloured as H-alpha plus H-beta at the recombination ratio.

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
HALPHA_URL = "https://lambda.gsfc.nasa.gov/data/foregrounds/halpha/lambda_halpha_fwhm06_0512.fits"
ATTRIBUTION = ("Sky dome: ESA Gaia DR3 (Gaia Collaboration, Vallenari et al. 2023), processed by the Gaia "
               "DPAC; summed in Galactic bins. Licence CC BY-SA 3.0 IGO. H-alpha: Finkbeiner 2003 (ApJS 146, "
               "407), from WHAM, VTSS and SHASSA, via NASA LAMBDA.")

# Gaia DR3 photometric zero points (Riello et al. 2021), VEGAMAG.
ZP_G, ZP_BP, ZP_RP = 25.6874, 25.3385, 24.7479
SOURCE_ID_PER_L12 = 2 ** 35          # source_id = HEALPix level-12 nested index * 2^35 + ...
L1_PIXELS, L12_PER_L1 = 48, 4 ** 11
MAXREC = 1_000_000                   # rows per answer (the archive's default is 50,000)
MAG_ZERO = 20.0                      # a texel value of 1 is 20 mag/arcsec^2 (V)
MAGIC, VERSION, HEADER = b"SCSK", 2, 48

# H-alpha photometry. One Rayleigh is 10^6 / 4pi photons cm^-2 s^-1 sr^-1; at 656.3 nm that is
# 5.66e-21 W m^-2 per arcsec^2. H-beta comes with it at the recombination (case B) ratio, 1/2.86
# in energy. Their illuminance (683 lm/W times the eye's response) over that of a V = 0 star
# (2.54e-6 lux) gives the V-equivalent surface brightness.
RAYLEIGH_W_M2_ARCSEC2 = 1e6 / (4 * np.pi) * 1e4 * (6.62607e-34 * 2.99792458e8 / 656.28e-9) / 4.2545170e10
HBETA_PER_HALPHA = 1 / 2.86
LUX_V0 = 2.54e-6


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
    split = hi12 - lo12 >= 4 and not path.exists() and any(path.parent.glob(f"{path.stem}-0*.csv")) and not refetch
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


# ---- H-alpha ------------------------------------------------------------------------------

def read_healpix_fits(path: Path) -> tuple[int, str, np.ndarray]:
    """A HEALPix map in a FITS binary table of one float column -> (nside, ordering, values)."""
    data = path.read_bytes()
    cards: dict[str, str] = {}
    pos, hdu = 0, 0
    while True:  # walk the headers (2880-byte blocks of 80-character cards) to the first table
        block_cards = {}
        while True:
            block = data[pos:pos + 2880].decode("ascii")
            pos += 2880
            ended = False
            for i in range(0, 2880, 80):
                card = block[i:i + 80]
                key = card[:8].strip()
                if key == "END":
                    ended = True
                    break
                if card[8:10] == "= ":
                    block_cards[key] = card[10:].split("/")[0].strip().strip("'").strip()
            if ended:
                break
        if hdu > 0 and block_cards.get("XTENSION") == "BINTABLE":
            cards = block_cards
            break
        size = int(block_cards.get("NAXIS1", 0)) * int(block_cards.get("NAXIS2", 0)) if int(block_cards.get("NAXIS", 0)) else 0
        pos += -(-size // 2880) * 2880
        hdu += 1
    if cards.get("TFIELDS") != "1" or not cards.get("TFORM1", "").endswith("E"):
        raise ValueError(f"{path.name}: expected one float column")
    rows, width = int(cards["NAXIS2"]), int(cards["NAXIS1"])
    values = np.frombuffer(data, ">f4", count=rows * width // 4, offset=pos).astype(np.float64)
    return int(cards["NSIDE"]), cards["ORDERING"].upper(), values


def _spread_bits(v: np.ndarray, bits: int) -> np.ndarray:
    out = np.zeros_like(v)
    for k in range(bits):
        out |= ((v >> k) & 1) << (2 * k)
    return out


def ang2pix_nest(nside: int, theta: np.ndarray, phi: np.ndarray) -> np.ndarray:
    """HEALPix nested pixel index of colatitude theta, longitude phi (radians); Gorski et al. 2005."""
    order = int(np.log2(nside))
    z = np.cos(theta)
    za = np.abs(z)
    tt = np.mod(phi, 2 * np.pi) / (0.5 * np.pi)  # [0, 4)
    face = np.empty(z.shape, np.int64)
    ix = np.empty(z.shape, np.int64)
    iy = np.empty(z.shape, np.int64)

    eq = za <= 2.0 / 3.0
    t1 = nside * (0.5 + tt[eq])
    t2 = nside * z[eq] * 0.75
    jp = (t1 - t2).astype(np.int64)
    jm = (t1 + t2).astype(np.int64)
    ifp, ifm = jp >> order, jm >> order
    face[eq] = np.where(ifp == ifm, ifp | 4, np.where(ifp < ifm, ifp, ifm + 8))
    ix[eq] = jm & (nside - 1)
    iy[eq] = nside - (jp & (nside - 1)) - 1

    pol = ~eq
    ntt = np.minimum(tt[pol].astype(np.int64), 3)
    tp = tt[pol] - ntt
    tmp = nside * np.sqrt(3.0 * (1.0 - za[pol]))
    jp = np.minimum((tp * tmp).astype(np.int64), nside - 1)
    jm = np.minimum(((1.0 - tp) * tmp).astype(np.int64), nside - 1)
    north = z[pol] >= 0
    face[pol] = np.where(north, ntt, ntt + 8)
    ix[pol] = np.where(north, nside - jm - 1, jp)
    iy[pol] = np.where(north, nside - jp - 1, jm)
    return face * nside * nside + _spread_bits(ix, order) + (_spread_bits(iy, order) << 1)


def emission_color() -> tuple[np.ndarray, float]:
    """(linear sRGB of H-alpha + H-beta, brightest channel 1; V flux per arcsec^2 of one Rayleigh,
    relative to a V = 0 star)."""
    lam = np.array([656.28, 486.13])
    energy = np.array([1.0, HBETA_PER_HALPHA])
    x, y, z = color._cie_cmf(lam)
    xyz = np.array([x @ energy, y @ energy, z @ energy])
    rgb = np.clip(color._XYZ_TO_LINEAR_SRGB @ xyz, 0.0, None)
    lux = 683.0 * RAYLEIGH_W_M2_ARCSEC2 * float(y @ energy)
    return rgb / rgb.max(), lux / LUX_V0


def halpha_layer(raw: Path, refetch: bool, W: int, H: int) -> np.ndarray:
    """(H, W) H-alpha intensity in Rayleighs on the dome's grid (mean of 3x3 samples per texel)."""
    path = net.cached(raw / HALPHA_URL.rsplit("/", 1)[1], lambda: net.get(HALPHA_URL, timeout=600), refetch)
    nside, ordering, values = read_healpix_fits(path)
    if ordering != "NESTED":
        raise ValueError(f"{path.name}: expected NESTED ordering, got {ordering}")
    out = np.zeros((H, W))
    sub = (np.arange(3) + 0.5) / 3
    for fy in sub:
        b = np.radians(-90.0 + (np.arange(H) + fy) * 180.0 / H)
        for fx in sub:
            l = np.radians((np.arange(W) + fx) * 360.0 / W)
            ll, bb = np.meshgrid(l, b)
            out += values[ang2pix_nest(nside, 0.5 * np.pi - bb, ll)]
    return np.clip(out / 9.0, 0.0, None)  # the composite has slightly negative noise in empty sky


def card_grid(place: dict, H: int, W: int, reach_r: float = 1.0):
    """The dome texels (rows, cols) near a card, with the card's window there (its soft edge, as
    nebulae.window) and the window radius (1 at the ellipse touching the card's edges); out to
    reach_r of that. None if the card misses the grid."""
    from . import nebulae as neb
    from ..coords import A_G

    g = A_G @ _unit(place["ra"], place["dec"])
    l0, b0 = np.degrees(np.arctan2(g[1], g[0])) % 360, np.degrees(np.arcsin(g[2]))
    reach = 0.75 * reach_r * np.hypot(place["width_arcmin"], place["height_arcmin"]) / 60 + 360 / W
    rows = np.nonzero(np.abs(-90 + (np.arange(H) + 0.5) * 180 / H - b0) <= reach)[0]
    span = min(180.0, reach / max(np.cos(np.radians(min(abs(b0) + reach, 89.9))), 1e-3))
    cols = np.nonzero(np.abs(((np.arange(W) + 0.5) * 360 / W - l0 + 180) % 360 - 180) <= span)[0]
    if not len(rows) or not len(cols):
        return None
    ra, dec = texel_icrs(rows, cols, H, W)
    # Behind the tangent point (more than 90 degrees off) the projection folds: no window there.
    front = _unit_grid(ra, dec) @ _unit(place["ra"], place["dec"]) > 0
    w, h = 1000.0, 1000.0 * place["height_arcmin"] / place["width_arcmin"]
    with np.errstate(divide="ignore", invalid="ignore"):
        x, y = neb.sky_to_pixel(ra, dec, place, w, h)
    u, v = x / w, y / h
    radius = np.where(front, np.hypot((u - 0.5) / 0.5, (v - 0.5) / 0.5), np.inf)
    return rows, cols, np.where(front, neb.window(u, v), 0.0), radius


def texel_icrs(rows: np.ndarray, cols: np.ndarray, H: int, W: int) -> tuple[np.ndarray, np.ndarray]:
    """(ra, dec) in degrees of the dome texels' centres, as (len(rows), len(cols)) grids."""
    from ..coords import A_G

    ll, bb = np.meshgrid(np.radians((cols + 0.5) * 360 / W), np.radians(-90 + (rows + 0.5) * 180 / H))
    gal = np.stack([np.cos(bb) * np.cos(ll), np.cos(bb) * np.sin(ll), np.sin(bb)], axis=-1)
    icrs = gal @ A_G                       # A_G is a rotation: its transpose maps back
    return np.degrees(np.arctan2(icrs[..., 1], icrs[..., 0])) % 360, np.degrees(np.arcsin(np.clip(icrs[..., 2], -1, 1)))


def _unit_grid(ra: np.ndarray, dec: np.ndarray) -> np.ndarray:
    a, d = np.radians(ra), np.radians(dec)
    return np.stack([np.cos(d) * np.cos(a), np.cos(d) * np.sin(a), np.sin(d)], axis=-1)


def has_image(r) -> bool:
    """A card with an image (a dark cloud's card has none: it is only a name and a place)."""
    return isinstance(r.get("texture"), str) and bool(r.get("texture"))


def _place(r) -> dict:
    return {"ra": r["ra_deg"], "dec": r["dec_deg"], "width_arcmin": r["width_arcmin"],
            "height_arcmin": r["height_arcmin"], "north_deg": r["north_deg"]}


def mask_nebulae(halpha: np.ndarray, nebulae: pd.DataFrame, tex_dir: Path | None = None) -> int:
    """Draw each card's light once. A photograph's or galaxy's patch is removed from the hydrogen
    glow (with the card's own soft edge); a survey card holds only the nebula's structure, so its
    own light is taken out and the smooth glow beneath stays. Returns the texels touched."""
    from . import nebulae as neb                          # (it imports this module)
    H, W = halpha.shape
    touched = 0
    for _, r in nebulae.iterrows():
        if not has_image(r):
            continue
        if tex_dir is not None and neb.is_survey(r):
            rows, cols, light = neb.survey_light_on_dome(r, tex_dir, H, W)
            sub = halpha[np.ix_(rows, cols)]
            halpha[np.ix_(rows, cols)] = np.clip(sub - light, 0, None)
            touched += int((light > 0).sum())
    for _, r in nebulae.iterrows():
        if not has_image(r) or (tex_dir is not None and neb.is_survey(r)):
            continue
        grid = card_grid(_place(r), H, W)
        if grid is None:
            continue
        rows, cols, win, _ = grid
        halpha[np.ix_(rows, cols)] *= 1.0 - win
        touched += int((win > 0).sum())
    return touched


GALAXY_FLOOR = (1.0, 1.25)  # window radii of the ring that gives the Milky Way's level around a galaxy


def _galaxy_split(img: np.ndarray, place: dict):
    """(rows, cols, win, the dome's RGB there, the Milky Way's level around the card (RGB))."""
    H, W, _ = img.shape
    rows, cols, win, radius = card_grid(place, H, W, reach_r=GALAXY_FLOOR[1])
    rgb = img[np.ix_(rows, cols)][..., :3]
    ring = (radius >= GALAXY_FLOOR[0]) & (radius < GALAXY_FLOOR[1])
    return rows, cols, win, rgb, np.median(rgb[ring], axis=0)


def galaxy_excess(img: np.ndarray, place: dict, bins_per_deg: int) -> float:
    """The V flux (relative to a V = 0 star) of a galaxy's glow in the dome: its light above the
    Milky Way's level around it, under the card's window. A card holding this much light replaces
    it exactly, once flatten_galaxies lowers the dome there."""
    rows, cols, win, rgb, floor = _galaxy_split(img, place)
    H = img.shape[0]
    b_edges = np.radians(np.linspace(-90.0, 90.0, H + 1))
    omega = (np.radians(1.0 / bins_per_deg) * np.diff(np.sin(b_edges)) * (180 / np.pi * 3600) ** 2)[rows]
    lum = (rgb - floor) @ np.array([0.2126, 0.7152, 0.0722])
    return float((lum * win * omega[:, None]).sum() * 10 ** (-0.4 * MAG_ZERO))


def flatten_galaxies(img: np.ndarray, nebulae: pd.DataFrame) -> int:
    """Under each galaxy card, lower the dome's starlight to the Milky Way's level around it (with
    the card's soft edge): the card draws the galaxy. Returns the galaxies done."""
    done = 0
    galaxies = nebulae[(nebulae["galaxy"].fillna(0).astype(int) == 1) & nebulae.apply(has_image, axis=1)]
    for _, r in galaxies.iterrows():
        # A card within a larger galaxy's (the Tarantula in the LMC) takes its light from that card.
        if any(o["width_arcmin"] > r["width_arcmin"] and _separation(o, r) < 0.375 * o["width_arcmin"] / 60
               for _, o in galaxies.iterrows()):
            continue
        rows, cols, win, rgb, floor = _galaxy_split(img, _place(r))
        img[np.ix_(rows, cols, [0, 1, 2])] = rgb * (1.0 - win)[..., None] + floor * win[..., None]
        done += 1
    return done


def _separation(a, b) -> float:
    """Degrees between two cards' centres."""
    return float(np.degrees(np.arccos(np.clip(_unit(a["ra_deg"], a["dec_deg"]) @ _unit(b["ra_deg"], b["dec_deg"]), -1, 1))))


def _unit(ra_deg: float, dec_deg: float) -> np.ndarray:
    a, d = np.radians(ra_deg), np.radians(dec_deg)
    return np.array([np.cos(d) * np.cos(a), np.cos(d) * np.sin(a), np.sin(d)])


def make_dome(t: pd.DataFrame, bins_per_deg: int, halpha: np.ndarray | None = None) -> tuple[np.ndarray, dict]:
    """(H, W, 4) float32: linear RGB with the brightest channel = 10^(-0.4 (S_V - MAG_ZERO)) (the
    stars), alpha the same for the hydrogen glow (halpha, Rayleighs); row 0 is b = -90."""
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
    if halpha is not None:
        _, per_rayleigh = emission_color()
        img[..., 3] = halpha * per_rayleigh * 10 ** (0.4 * MAG_ZERO)
        stats["halpha_max_r"] = round(float(halpha.max()), 1)
        stats["halpha_brightest_sb"] = round(float(-2.5 * np.log10(halpha.max() * per_rayleigh)), 2)
    return img, stats


def write(path: Path, img: np.ndarray, mag_min: float) -> None:
    H, W, _ = img.shape
    rgb, _ = emission_color()
    header = struct.pack("<4sHHIIff3f12x", MAGIC, VERSION, HEADER, W, H, MAG_ZERO, mag_min, *rgb)
    assert len(header) == HEADER
    tmp = path.with_suffix(".part")
    with open(tmp, "wb") as f:
        f.write(header)
        f.write(np.clip(img, 0, 60000).astype("<f2").tobytes())
    tmp.replace(path)


def build(build_dir: Path, refetch: bool, mag_min: float = 9.0, bins_per_deg: int = 5) -> dict:
    t = fetch(mag_min, bins_per_deg, refetch)
    halpha = halpha_layer(net.raw_dir("halpha"), refetch, 360 * bins_per_deg, 180 * bins_per_deg)
    masked, galaxies = 0, 0
    cards = pd.read_csv(build_dir / "nebulae.tsv", sep="\t") if (build_dir / "nebulae.tsv").exists() else None
    if cards is not None:
        masked = mask_nebulae(halpha, cards, build_dir / "textures")
    img, stats = make_dome(t, bins_per_deg, halpha)
    if cards is not None:
        galaxies = flatten_galaxies(img, cards)
    stats["halpha_texels_left_to_nebulae"] = masked
    stats["galaxies_left_to_cards"] = galaxies
    write(build_dir / "sky_dome.scsk", img, mag_min)
    stats["mag_min_g"] = mag_min
    print(f"  sky dome {stats['width']}x{stats['height']}: {stats['sources']:,} Gaia sources, "
          f"median {stats['sb_v_median']} V mag/arcsec^2, brightest {stats['sb_v_brightest']}; H-alpha up to "
          f"{stats['halpha_max_r']} R ({stats['halpha_brightest_sb']} mag/arcsec^2)")
    return stats
