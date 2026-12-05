"""Nebulae: nearby showpieces as image cards at their real place, size and brightness.

Each nebula is an image (an ESO or NOIRLab observatory image for the bright showpieces, whose
cores the sky surveys saturate; else a DSS2 colour cutout from CDS's hips2fits), placed at its distance and facing the Sun: exactly
right from near Earth, and faded by the engine as the view moves away from Earth's line of sight.

Per image:
  stars removed: every Gaia DR3 star in the field masked (radius by magnitude), with the small
                 points Gaia's list misses found by a median filter, and the holes filled from
                 their surroundings (push-pull: a weighted image pyramid);
  background:    the sky level along the border subtracted, and the edges faded to zero, so the
                 card holds the nebula alone (the dome holds the sky behind it);
  brightness:    scaled so the card's total light is the nebula's integrated V magnitude, in the
                 dome's surface-brightness units (sky.MAG_ZERO).

The Magellanic Clouds (GALAXIES) are cards too, at their distance, but a galaxy is made of stars:
  image:         a DSS2 colour mosaic from hips2fits, cut in tiles on one gnomonic grid (exact
                 astrometry, so no fit);
  stars removed: only those the engine draws as points (the catalogue's and Gaia's, to the sky
                 dome's cut); every fainter star stays, as the galaxy's own light;
  brightness:    the light the sky dome holds for the galaxy (its glow above the Milky Way's level
                 around it, under the card's window), so the card replaces it exactly: the sky
                 stage then lowers the dome under the card to that surrounding level.

Writes nebulae.tsv and textures/neb_<id>.png (spec in docs/data-format.md). Downloads are cached
in data/raw/nebulae/.
"""

import io
import math
import re
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import pandas as pd
from PIL import Image, ImageFilter

from . import net, sky

HIPS2FITS = "https://alasky.cds.unistra.fr/hips-image-services/hips2fits"
# Observatory image archives (both run the same publishing software, so their pages read alike).
ARCHIVES = {"eso": ("https://www.eso.org/public/images/{id}/", "ESO"),
            "noirlab": ("https://noirlab.edu/public/images/{id}/", "NOIRLab")}
DSS_CREDIT = "DSS2 colour (STScI Digitized Sky Survey; CDS hips2fits)"
DSS_LICENCE = "Digitized Sky Surveys: STScI, under U.S. Government grant NAG W-2166; non-commercial use with credit"
OBSERVATORY_LICENCE = "CC BY 4.0"
MAX_SIZE = 2048  # texture's longest side, pixels
ATTRIBUTION = ("Nebula images: ESO and NOIRLab (CC BY 4.0; credits per image in nebulae.tsv) and the Digitized Sky "
               "Surveys (STScI, via CDS hips2fits; also the Magellanic Clouds). Positions and planetary-nebula "
               "parallaxes: SIMBAD. Magellanic Cloud distances: Pietrzynski et al. 2019, Graczyk et al. 2020.")


@dataclass(frozen=True)
class Nebula:
    id: str
    name: str
    simbad: str               # SIMBAD identifier: position, size, type
    aliases: str              # also found by search (comma-separated)
    vmag: float               # integrated V magnitude (commonly catalogued values; approximate)
    image: str = ""           # "eso:<id>" or "noirlab:<id>"; empty: a DSS2 colour cutout
    dss_fov_deg: float = 0.0  # DSS cutout width
    dist_simbad: str = ""     # SIMBAD object whose parallax gives the distance (default: simbad)
    dist_pc: float = 0.0      # else a fixed distance...
    dist_ref: str = ""        # ...and its source
    description: str = ""     # a few sentences about the object, shown in the engine's panel


@dataclass(frozen=True)
class Galaxy:
    id: str
    name: str
    simbad: str               # SIMBAD identifier: centre
    aliases: str
    card_deg: float           # the card's width and height (its window shows fully within 3/4 of it)
    size_px: int              # the image's width and height
    dist_pc: float
    dist_ref: str
    description: str


GALAXIES = [
    Galaxy("lmc", "Large Magellanic Cloud", "NAME LMC", "LMC,Nubecula Major", 14.0, 8192, 49590.0,
           "Pietrzyński et al. 2019 (Nature 567, 200), eclipsing binaries",
           "The largest of the Milky Way's satellite galaxies, about 50,000 parsecs away and some 10% of our "
           "Galaxy's mass, plain to the eye from the southern hemisphere. A barred spiral disrupted into an "
           "irregular shape by the Milky Way's and the Small Cloud's pull. It is rich in gas and forming "
           "stars: its Tarantula Nebula is the most active star-forming region in the Local Group, and in "
           "1987 it held the nearest supernova seen since the telescope was invented."),
    Galaxy("smc", "Small Magellanic Cloud", "NAME SMC", "SMC,Nubecula Minor", 7.0, 4096, 62440.0,
           "Graczyk et al. 2020 (ApJ 904, 13), eclipsing binaries",
           "A dwarf irregular galaxy about 62,000 parsecs away, the Large Cloud's smaller companion. The two "
           "trail a stream of hydrogen, the Magellanic Stream, torn out as they fall around the Milky Way, and "
           "a bridge of gas and young stars joins them. Poor in heavy elements, it shows how stars form in "
           "conditions like the early universe's. It is seen nearly end-on: it is stretched some 20,000 "
           "parsecs along our line of sight."),
]
TILE = 2048  # hips2fits cutout size for the mosaics


NEBULAE = [
    Nebula("m42", "Orion Nebula", "M 42", "M42,NGC 1976", 4.0, image="eso:eso1723a",
           dist_simbad="NAME Orion Nebula Cluster",
           description="The nearest large stellar nursery, the fuzzy middle 'star' of Orion's sword. Its gas "
                       "is lit by the Trapezium, a knot of hot young stars at its heart; the hottest, θ¹ "
                       "Orionis C, is some 30 times the Sun's mass. Its cluster's stars are only one to "
                       "three million years old, and Hubble found discs of planet-forming material around "
                       "many of them. It is a blister on the face of a much larger dark molecular cloud."),
    Nebula("m8", "Lagoon Nebula", "M 8", "M8,NGC 6523", 6.0, image="eso:eso1403a", dist_simbad="NGC 6530",
           description="A large star-forming cloud in Sagittarius, seen against the bright star fields toward "
                       "the centre of the Galaxy and visible to the naked eye from dark sites. A dark lane of "
                       "dust across it gives it its name. The young cluster NGC 6530 sits in it, and its "
                       "brightest knot, the Hourglass, is lit by the massive young star Herschel 36. The red "
                       "is hydrogen glowing under the stars' ultraviolet light."),
    Nebula("ngc7293", "Helix Nebula", "NGC 7293", "NGC 7293", 7.6, image="eso:eso0907a",
           description="One of the nearest planetary nebulae: the outer layers of a dying Sun-like star, cast "
                       "off over the last ten thousand years or so and lit by the star's exposed core, now a "
                       "white dwarf of about 100,000 K. The blue-green inside is oxygen, the red rim hydrogen "
                       "and nitrogen. Its inner edge holds thousands of comet-like knots of gas, each about the "
                       "size of the Solar System. The Sun will end the same way in about five billion years."),
    Nebula("m57", "Ring Nebula", "M 57", "M57,NGC 6720", 8.8, image="noirlab:noao-m57largeblock",
           description="A planetary nebula in Lyra: gas thrown off by a dying star, now a white dwarf at its "
                       "centre, over the last few thousand years. The ring is most likely a barrel-shaped "
                       "shell seen nearly end-on, so we look through its open ends. Its colours sort the gas by "
                       "how hard it is ionised: oxygen glows green-blue near the hot star, hydrogen and nitrogen "
                       "red farther out."),
    Nebula("m27", "Dumbbell Nebula", "M 27", "M27,NGC 6853", 7.5, image="noirlab:noao-m27-kpno-mayall-4-m",
           description="The first planetary nebula ever found, by Charles Messier in 1764, and one of the "
                       "brightest. A dying star's outer layers are expanding from it, lit by its hot core, now "
                       "a white dwarf. Its bright 'apple core' is the dense waist of an hourglass-shaped shell "
                       "seen from the side; the fainter red wings around it fill out the rest. It is thought to "
                       "be some ten thousand years old."),
    Nebula("m1", "Crab Nebula", "M 1", "M1,NGC 1952", 8.4, image="noirlab:iotw2311a",
           dist_pc=2000.0, dist_ref="Trimble 1973 (PASP 85, 579)",
           description="The wreck of a star that exploded as a supernova seen from Earth in 1054, bright enough "
                       "to see by day for weeks, as Chinese astronomers recorded. At its centre a pulsar, a "
                       "neutron star some 20 km across spinning 30 times a second, powers the bluish glow of "
                       "electrons spiralling in magnetic fields. The red-orange filaments are the star's "
                       "debris, still flying outward at about 1,500 km/s."),
]

KIND = {"HII": "emission nebula (H II region)", "PN": "planetary nebula", "SNR": "supernova remnant",
        "RNe": "reflection nebula", "OpC": "emission nebula (H II region)"}


# ---- sources --------------------------------------------------------------------------------

def simbad_info(refetch: bool) -> pd.DataFrame:
    ids = sorted({n.simbad for n in NEBULAE} | {n.dist_simbad for n in NEBULAE if n.dist_simbad}
                 | {g.simbad for g in GALAXIES})
    quoted = ",".join("'" + i.replace("'", "''") + "'" for i in ids)
    q = ("SELECT i.id AS ident, b.main_id, b.otype, b.ra, b.dec, b.plx_value, b.plx_err, b.plx_bibcode, "
         "b.galdim_majaxis, b.galdim_minaxis FROM ident AS i JOIN basic AS b ON b.oid = i.oidref "
         f"WHERE i.id IN ({quoted})")
    path = net.raw_dir("nebulae") / "simbad.csv"

    def load(again: bool) -> pd.DataFrame:
        net.cached(path, lambda: net.first_working(
            net.SIMBAD_TAP, lambda u: net.get(u, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv", "QUERY": q})),
            again)
        t = pd.read_csv(path, keep_default_na=False, na_values=[""])
        t["key"] = t["ident"].map(_norm)
        return t.set_index("key")

    t = load(refetch)
    if not refetch and not {_norm(i) for i in ids} <= set(t.index):  # cached before an object was added
        t = load(True)
    return t


def _norm(ident: str) -> str:
    return " ".join(str(ident).split()).upper()


def _tidy_credit(text: str) -> str:
    """The page's credit line as one clean line: no spaces around slashes, and a separator before
    the processing credit, which the page sets on a line of its own."""
    text = re.sub(r"\s*/\s*", "/", " ".join(text.split()))
    return re.sub(r"(?<=[^,;]) (Image processing:)", r"; \1", text, flags=re.I)


def observatory_image(image: str, refetch: bool) -> tuple[np.ndarray, dict]:
    """An ESO or NOIRLab image ("eso:<id>") and its sky placement from its page: centre, field of
    view, orientation, credit; the image itself is the largest JPEG up to 4k the page offers."""
    archive, iid = image.split(":", 1)
    page_url, who = ARCHIVES[archive]
    page_url = page_url.format(id=iid)
    raw = net.raw_dir("nebulae")
    page = net.cached(raw / f"{iid}.html", lambda: net.get(page_url, allow_html=True), refetch)
    html = page.read_text("utf-8", "replace")
    text = re.sub(r"\s+", " ", re.sub(r"<[^>]+>", " ", html)).replace("&deg;", "°").replace("&deg", "°")
    ra = re.search(r"Position \(RA\): (\d+) (\d+) ([\d.]+)", text)
    dec = re.search(r"Position \(Dec\): ([-+]?)(\d+)° (\d+)' ([\d.]+)", text)
    fov = re.search(r"Field of view: ([\d.]+) x ([\d.]+) arcminutes", text)
    orient = re.search(r"Orientation: North is ([\d.]+)° (left|right) of vertical", text)
    credit = re.search(r"Credit: (.+?) (?:Usage of|About the Image)", text)
    links = {m.group(1): m.group(0)[6:-1] for m in
             re.finditer(r'href="https://[^"]+/images/(publicationjpg|large|screen)/' + re.escape(iid) + r'\.jpg"', html)}
    url = links.get("publicationjpg") or links.get("large") or links.get("screen")
    if not (ra and dec and fov and orient and credit and url):
        raise net.ServiceError(f"{image}: no coordinates, credit or image link on its page")
    sign = -1.0 if dec.group(1) == "-" else 1.0
    place = {
        "ra": 15.0 * (int(ra.group(1)) + int(ra.group(2)) / 60 + float(ra.group(3)) / 3600),
        "dec": sign * (int(dec.group(2)) + int(dec.group(3)) / 60 + float(dec.group(4)) / 3600),
        "width_arcmin": float(fov.group(1)), "height_arcmin": float(fov.group(2)),
        "north_deg": float(orient.group(1)) * (1.0 if orient.group(2) == "right" else -1.0),
        "credit": _tidy_credit(credit.group(1)), "licence": OBSERVATORY_LICENCE, "source_url": page_url,
    }
    jpg = net.cached(raw / f"{iid}.jpg", lambda: net.get(url, timeout=600), refetch)
    return _load(jpg.read_bytes()), place


def dss_image(nid: str, ra: float, dec: float, fov_deg: float, refetch: bool) -> tuple[np.ndarray, dict]:
    size = 1024
    params = {"hips": "CDS/P/DSS2/color", "width": str(size), "height": str(size), "fov": f"{fov_deg:g}",
              "projection": "TAN", "coordsys": "icrs", "ra": f"{ra:.6f}", "dec": f"{dec:.6f}", "format": "png"}
    png = net.cached(net.raw_dir("nebulae") / f"dss_{nid}.png", lambda: net.get(HIPS2FITS, params, timeout=300), refetch)
    place = {"ra": ra, "dec": dec, "width_arcmin": fov_deg * 60, "height_arcmin": fov_deg * 60, "north_deg": 0.0,
             "credit": DSS_CREDIT, "licence": DSS_LICENCE, "source_url": "https://alasky.cds.unistra.fr/hips-image-services/hips2fits"}
    return _load(png.read_bytes()), place


def dss_mosaic(gal: Galaxy, ra: float, dec: float, refetch: bool) -> tuple[np.ndarray, dict]:
    """A DSS2 colour image of gal.size_px square on one gnomonic grid centred on (ra, dec), north up,
    fetched in TILE-square pieces (each cached). Its scale makes the tangent plane's half-width
    tan(card / 2), as the engine's card (and sky_to_pixel) take it."""
    import json
    n = gal.size_px
    cdelt = math.degrees(2.0 * math.tan(math.radians(gal.card_deg) / 2.0) / n)
    img = np.zeros((n, n, 3), np.float32)
    for i in range(n // TILE):          # tile rows, from the south (FITS y runs north)
        for j in range(n // TILE):      # tile columns, from the east (x runs west)
            wcs = {"NAXIS": 2, "NAXIS1": TILE, "NAXIS2": TILE, "CTYPE1": "RA---TAN", "CTYPE2": "DEC--TAN",
                   "CRVAL1": ra, "CRVAL2": dec, "CDELT1": -cdelt, "CDELT2": cdelt, "RADESYS": "ICRS",
                   "CRPIX1": n / 2 + 0.5 - TILE * j, "CRPIX2": n / 2 + 0.5 - TILE * i}
            params = {"hips": "CDS/P/DSS2/color", "wcs": json.dumps(wcs), "format": "png"}
            png = net.cached(net.raw_dir("nebulae") / f"dss_{gal.id}_{n}_{i}_{j}.png",
                             lambda: net.get(HIPS2FITS, params, timeout=600), refetch)
            tile = np.asarray(Image.open(png).convert("RGB"), np.float32) / 255.0
            y0 = n - TILE * (i + 1)     # the PNG's row 0 is north
            img[y0:y0 + TILE, TILE * j:TILE * (j + 1)] = tile
    place = {"ra": ra, "dec": dec, "width_arcmin": gal.card_deg * 60, "height_arcmin": gal.card_deg * 60,
             "north_deg": 0.0, "credit": DSS_CREDIT, "licence": DSS_LICENCE,
             "source_url": "https://alasky.cds.unistra.fr/hips-image-services/hips2fits"}
    return img, place


def drawn_stars(ra: float, dec: float, radius_deg: float, build_dir: Path, cut: float) -> pd.DataFrame:
    """The stars the engine draws as points near (ra, dec): Gaia's to G = cut (the gaia stage's
    downloads) and the catalogue's (V, as G)."""
    from . import gaia_stars
    g = gaia_stars.fetch(False) if cut > 9.0 else pd.DataFrame(columns=["ra", "dec", "phot_g_mean_mag"])
    g = g[g["phot_g_mean_mag"] < cut].rename(columns={"phot_g_mean_mag": "g"})[["ra", "dec", "g"]]
    c = pd.read_csv(build_dir / "stars.info.tsv", sep="\t", usecols=["ra_deg", "dec_deg", "app_mag"])
    c = c.rename(columns={"ra_deg": "ra", "dec_deg": "dec", "app_mag": "g"}).dropna()
    t = pd.concat([g, c], ignore_index=True)
    a0, d0 = math.radians(ra), math.radians(dec)
    a, d = np.radians(t["ra"].to_numpy(float)), np.radians(t["dec"].to_numpy(float))
    cos_sep = np.sin(d0) * np.sin(d) + np.cos(d0) * np.cos(d) * np.cos(a - a0)
    return t[cos_sep > math.cos(math.radians(radius_deg))].reset_index(drop=True)


def _load(data: bytes) -> np.ndarray:
    im = Image.open(io.BytesIO(data)).convert("RGB")
    s = MAX_SIZE / max(im.size)
    if s < 1:
        im = im.resize((round(im.width * s), round(im.height * s)), Image.LANCZOS)
    return np.asarray(im, np.float32) / 255.0


def gaia_stars(nid: str, ra: float, dec: float, radius_deg: float, refetch: bool) -> pd.DataFrame:
    q = ("SELECT ra, dec, phot_g_mean_mag AS g FROM gaiadr3.gaia_source WHERE "
         f"1 = CONTAINS(POINT('ICRS', ra, dec), CIRCLE('ICRS', {ra:.6f}, {dec:.6f}, {radius_deg:.5f})) "
         "AND phot_g_mean_mag < 18")
    path = net.raw_dir("nebulae") / f"gaia_{nid}.csv"
    net.cached(path, lambda: net.get(sky.GAIA_TAP, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv",
                                                    "MAXREC": "500000", "QUERY": q}, timeout=600), refetch)
    return pd.read_csv(path)


# ---- geometry -------------------------------------------------------------------------------

def sky_to_pixel(ra, dec, place: dict, w: int, h: int) -> tuple[np.ndarray, np.ndarray]:
    """ICRS (deg) -> image pixel (x right, y down), for a gnomonic image centred on place's
    centre, place['width_arcmin'] across, north place['north_deg'] clockwise of vertical."""
    a0, d0 = np.radians(place["ra"]), np.radians(place["dec"])
    a, d = np.radians(np.asarray(ra, float)), np.radians(np.asarray(dec, float))
    cosc = np.sin(d0) * np.sin(d) + np.cos(d0) * np.cos(d) * np.cos(a - a0)
    xi = np.cos(d) * np.sin(a - a0) / cosc                                         # east
    eta = (np.cos(d0) * np.sin(d) - np.sin(d0) * np.cos(d) * np.cos(a - a0)) / cosc  # north
    # Radians of tangent plane per pixel: the half-width is tan(width / 2), as the engine's card.
    scale = 2.0 * np.tan(np.radians(place["width_arcmin"] / 60.0) / 2.0) / w
    west, north = -xi / scale, eta / scale
    phi = np.radians(place["north_deg"])
    x = w / 2 + west * np.cos(phi) + north * np.sin(phi)
    y = h / 2 - (north * np.cos(phi) - west * np.sin(phi))
    return x, y


def window(u, v):
    """The card's fade at fractional image position (u, v) in [0, 1]: 1 inside an ellipse
    filling 3/4 of the image, falling smoothly to 0 at the ellipse touching its edges, so no card
    shows its rectangle. sky.mask_nebulae takes the same shape out of the dome."""
    r = np.hypot((np.asarray(u) - 0.5) / 0.5, (np.asarray(v) - 0.5) / 0.5)
    t = np.clip((1.0 - r) / 0.25, 0.0, 1.0)
    return t * t * (3 - 2 * t)


def edge_window(h: int, w: int) -> np.ndarray:
    return window(((np.arange(w) + 0.5) / w)[None, :], ((np.arange(h) + 0.5) / h)[:, None])


# ---- image processing -----------------------------------------------------------------------

def srgb_to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(c):
    c = np.clip(c, 0, 1)
    return np.where(c <= 0.0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - 0.055)


LUMA = np.array([0.2126, 0.7152, 0.0722])


def _points(img: np.ndarray, k1: float, k2: float) -> tuple[np.ndarray, np.ndarray]:
    """(residual over a 7-pixel median, mask of points brighter than the median by k1 + k2 x it)."""
    im8 = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))
    med = (np.asarray(im8.filter(ImageFilter.MedianFilter(7)), np.float32) / 255.0) @ LUMA
    res = img @ LUMA - med
    return res, res > k1 + k2 * med


def detect_stars(img: np.ndarray, n: int = 150) -> np.ndarray:
    """Pixel positions (x, y) of compact points: local maxima of the residual over a median, at
    full, half and quarter resolution (a bright star is too big to stand out at full resolution),
    the n strongest at each scale."""
    out = []
    h, w, _ = img.shape
    for f in (1, 2, 4):
        im = img if f == 1 else np.asarray(Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8))
                                           .resize((w // f, h // f), Image.BOX), np.float32) / 255.0
        res, pts = _points(im, 0.05, 0.1)
        res8 = Image.fromarray((np.clip(res, 0, 1) * 255).astype(np.uint8))
        peak = np.asarray(res8.filter(ImageFilter.MaxFilter(9)), np.float32) / 255.0
        ys, xs = np.nonzero(pts & (np.abs(res - peak) < 1.5 / 255.0))
        order = np.argsort(-res[ys, xs])[:n]
        out.append(np.stack([(xs[order] + 0.5) * f, (ys[order] + 0.5) * f], axis=1))
    return np.concatenate(out)


def fit_place(img: np.ndarray, stars: pd.DataFrame, place: dict) -> tuple[dict, dict]:
    """Refine an image's centre, scale and orientation on its stars: the published values can be off
    by tens of pixels. The shift is found by voting over all detected-star / Gaia-star pairs, then
    centre, width and rotation are fitted by least squares on the matched pairs."""
    h, w, _ = img.shape
    det = detect_stars(img)
    bright = stars.sort_values("g").head(1000)
    x, y = sky_to_pixel(bright["ra"], bright["dec"], place, w, h)
    inside = (x > 0) & (x < w) & (y > 0) & (y < h)
    pred = np.stack([x[inside], y[inside]], axis=1)[:400]
    if len(det) < 8 or len(pred) < 8:
        return place, {"matched": 0}
    d = (det[:, None, :] - pred[None, :, :]).reshape(-1, 2)
    lim = 0.15 * max(w, h)  # published centres can be ~10 arcmin off (ESO eso1403a)
    d = d[(np.abs(d) < lim).all(axis=1)]
    hist, xe, ye = np.histogram2d(d[:, 0], d[:, 1], bins=int(2 * lim / 3), range=[[-lim, lim], [-lim, lim]])
    i, j = np.unravel_index(np.argmax(hist), hist.shape)
    shift = np.array([(xe[i] + xe[i + 1]) / 2, (ye[j] + ye[j + 1]) / 2])

    p = np.array([place["ra"], place["dec"], place["width_arcmin"], place["north_deg"]])
    ra_b, dec_b = bright["ra"].to_numpy()[inside][:400], bright["dec"].to_numpy()[inside][:400]

    def project(q):
        pl = dict(place, ra=q[0], dec=q[1], width_arcmin=q[2], north_deg=q[3])
        return np.stack(sky_to_pixel(ra_b, dec_b, pl, w, h), axis=1)

    radius, used, rms = 4.0, np.zeros(0, int), float("nan")
    for it in range(6):
        cur = project(p) + (shift if it == 0 else 0.0)
        dist = np.linalg.norm(det[:, None, :] - cur[None, :, :], axis=2)
        k = np.argmin(dist, axis=0)                       # nearest detection to each Gaia star
        used = np.nonzero(dist[k, np.arange(len(cur))] < radius)[0]
        if len(used) < 6:
            return place, {"matched": int(len(used))}
        target = det[k[used]]
        for _ in range(5):                                # Gauss-Newton on (ra, dec, width, north)
            r = (project(p)[used] - target).ravel()
            steps = np.array([1e-4, 1e-4, 1e-3 * p[2], 1e-3])
            J = np.stack([((project(p + np.eye(4)[m] * steps[m])[used] - target).ravel() - r) / steps[m]
                          for m in range(4)], axis=1)
            p = p - np.linalg.lstsq(J, r, rcond=None)[0]
        rms = float(np.sqrt(np.mean(np.sum((project(p)[used] - target) ** 2, axis=1))))
        radius = max(2.0, 3 * rms)
    fitted = dict(place, ra=float(p[0]), dec=float(p[1]), width_arcmin=float(p[2]),
                  height_arcmin=float(place["height_arcmin"] * p[2] / place["width_arcmin"]), north_deg=float(p[3]))
    return fitted, {"matched": int(len(used)), "rms_px": round(rms, 2),
                    "shift_px": round(float(np.linalg.norm(project(np.array([place["ra"], place["dec"], place["width_arcmin"], place["north_deg"]]))[used].mean(0) - project(p)[used].mean(0))), 1)}


def star_mask(img: np.ndarray, stars: pd.DataFrame, place: dict, points: bool = True,
              halo: float = 1.0, growth: float = 0.2) -> np.ndarray:
    """True where a star's light is: the listed stars (radius times halo, growing by 10^growth per
    magnitude brighter) plus, if points, small points standing out of a median-filtered copy."""
    h, w, _ = img.shape
    arcsec_px = place["width_arcmin"] * 60 / w
    mask = np.zeros((h, w), bool)
    x, y = sky_to_pixel(stars["ra"], stars["dec"], place, w, h)
    r_px = halo * (1.5 + 8.0 * 10 ** (-growth * (stars["g"].to_numpy() - 10.0))) / arcsec_px
    r_px = np.maximum(r_px, 2.0)
    inside = (x > -r_px) & (x < w + r_px) & (y > -r_px) & (y < h + r_px)
    for xc, yc, r in zip(x[inside], y[inside], r_px[inside]):
        x0, x1 = int(max(xc - r - 1, 0)), int(min(xc + r + 2, w))
        y0, y1 = int(max(yc - r - 1, 0)), int(min(yc + r + 2, h))
        yy, xx = np.mgrid[y0:y1, x0:x1]
        mask[y0:y1, x0:x1] |= (xx + 0.5 - xc) ** 2 + (yy + 0.5 - yc) ** 2 <= r * r
    if not points:
        return mask
    # Points Gaia's list misses (fainter stars, saturated cores' neighbours): brighter than the
    # local median by a margin, grown by a couple of pixels.
    _, points = _points(img, 0.035, 0.07)
    grown = Image.fromarray((points * 255).astype(np.uint8)).filter(ImageFilter.MaxFilter(5))
    return mask | (np.asarray(grown) > 0)


def _sum2(a: np.ndarray) -> np.ndarray:
    h, w = a.shape[:2]
    a = np.pad(a, ((0, h % 2), (0, w % 2)) + ((0, 0),) * (a.ndim - 2), mode="edge")
    return a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2]


def _up(a: np.ndarray, h: int, w: int) -> np.ndarray:
    u = np.repeat(np.repeat(a, 2, axis=0), 2, axis=1)[:h, :w]
    # soften the 2x2 blocks (a 3x3 box)
    p = np.pad(u, ((1, 1), (1, 1)) + ((0, 0),) * (u.ndim - 2), mode="edge")
    return sum(p[i:i + h, j:j + w] for i in range(3) for j in range(3)) / 9.0


def inpaint(img: np.ndarray, mask: np.ndarray) -> np.ndarray:
    """Fill img where mask is True from its surroundings (push-pull over a weighted pyramid)."""
    wt = (~mask).astype(np.float32)
    levels = [(img * wt[..., None], wt)]
    while min(levels[-1][1].shape) > 2:
        d, w = levels[-1]
        d2, w2 = _sum2(d), _sum2(w)
        f = np.minimum(w2, 1.0)
        d2 = d2 / np.maximum(w2, 1e-12)[..., None] * f[..., None]
        levels.append((d2, f))
    d, w = levels[-1]
    filled = d / np.maximum(w, 1e-12)[..., None]
    for d, w in reversed(levels[:-1]):
        filled = d + (1.0 - w)[..., None] * _up(filled, *w.shape)
    return filled


def process(img_srgb: np.ndarray, stars: pd.DataFrame, place: dict, vmag: float, points: bool = True,
            halo: float = 1.0, growth: float = 0.2) -> tuple[np.ndarray, float]:
    """-> (sRGB-encoded uint8 image, peak): the texel at 255 is `peak` in sky.MAG_ZERO units."""
    h, w, _ = img_srgb.shape
    clean = inpaint(img_srgb, star_mask(img_srgb, stars, place, points, halo, growth))
    del img_srgb
    lin = srgb_to_linear(np.clip(clean, 0, 1))
    border = np.zeros((h, w), bool)
    b = max(4, int(0.04 * min(h, w)))
    border[:b], border[-b:], border[:, :b], border[:, -b:] = True, True, True, True
    lin = np.clip(lin - np.percentile(lin[border], 25, axis=0), 0, None) * edge_window(h, w)[..., None]
    # Calibrate: total luminance over the card = the nebula's V flux.
    lum = lin @ np.array([0.2126, 0.7152, 0.0722])
    px_arcsec2 = (place["width_arcmin"] * 60 / w) * (place["height_arcmin"] * 60 / h)
    sb = 10 ** (-0.4 * vmag) / (lum.sum() * px_arcsec2)          # V flux per arcsec^2 per unit luminance
    peak_lin = float(lin.max())
    peak = peak_lin * sb * 10 ** (0.4 * sky.MAG_ZERO)
    out = (linear_to_srgb(lin / peak_lin) * 255 + 0.5).astype(np.uint8)
    return out, peak



# ---- build ----------------------------------------------------------------------------------

# DSS's photographic plates spread a star's light far wider than a CCD, and more so the brighter it is.
DSS_HALO, DSS_GROWTH = 2.5, 0.25


def build_galaxies(build_dir: Path, info: pd.DataFrame, refetch: bool) -> list[dict]:
    from . import gaia_stars
    cut = gaia_stars.MAG_LIMIT if (build_dir / "gaia_stars.scst").exists() else 9.0
    bins = 5
    dome, _ = sky.make_dome(sky.fetch(cut, bins, refetch), bins)
    rows = []
    for gal in GALAXIES:
        s = info.loc[_norm(gal.simbad)]
        img, place = dss_mosaic(gal, float(s["ra"]), float(s["dec"]), refetch)
        flux = sky.galaxy_excess(dome, place, bins)          # V flux (V = 0 is 1) the card takes over
        vmag = -2.5 * math.log10(flux)
        stars = drawn_stars(place["ra"], place["dec"], 0.75 * gal.card_deg, build_dir, cut)
        out, peak = process(img, stars, place, vmag, points=False, halo=DSS_HALO, growth=DSS_GROWTH)
        del img
        tex = f"neb_{gal.id}.png"
        Image.fromarray(out).save(build_dir / "textures" / tex, compress_level=6)
        rows.append({
            "id": gal.id, "name": gal.name, "aliases": gal.aliases, "kind": "galaxy (satellite of the Milky Way)",
            "simbad_id": str(s["main_id"]).strip(), "ra_deg": round(place["ra"], 6), "dec_deg": round(place["dec"], 6),
            "dist_pc": gal.dist_pc, "dist_ref": gal.dist_ref,
            "width_arcmin": place["width_arcmin"], "height_arcmin": place["height_arcmin"], "north_deg": 0.0,
            "vmag": round(vmag, 2), "peak": float(f"{peak:.5g}"), "texture": tex, "galaxy": 1,
            "credit": place["credit"], "licence": place["licence"], "source_url": place["source_url"],
            "description": gal.description, "stars_masked": int(len(stars)), "astrometry_stars": 0,
            "astrometry_rms_px": None,
        })
        print(f"  {gal.name}: {gal.size_px}x{gal.size_px} ({gal.card_deg * 3600 / gal.size_px:.1f}\"/px), "
              f"{len(stars):,} drawn stars removed, light from the dome V = {vmag:.2f}, peak {peak:.3g}")
    return rows


def build(build_dir: Path, refetch: bool) -> tuple[pd.DataFrame, dict]:
    info = simbad_info(refetch)
    tex_dir = build_dir / "textures"
    tex_dir.mkdir(exist_ok=True)
    rows = []
    for n in NEBULAE:
        s = info.loc[_norm(n.simbad)]
        if n.image:
            img, place = observatory_image(n.image, refetch)
        else:
            img, place = dss_image(n.id, float(s["ra"]), float(s["dec"]), n.dss_fov_deg, refetch)
        if n.dist_pc > 0:
            dist, ref = n.dist_pc, n.dist_ref
        else:
            d = info.loc[_norm(n.dist_simbad or n.simbad)]
            dist = 1000.0 / float(d["plx_value"])
            ref = f"parallax {float(d['plx_value']):.3f} ± {float(d['plx_err']):.3f} mas ({d['plx_bibcode']}, via SIMBAD)"
            if n.dist_simbad:
                ref += f", of {d['main_id'].strip()}"
        h, w, _ = img.shape
        radius = 0.5 * math.hypot(place["width_arcmin"], place["height_arcmin"]) / 60.0
        stars = gaia_stars(n.id, place["ra"], place["dec"], radius, refetch)
        place, fit = fit_place(img, stars, place)
        out, peak = process(img, stars, place, n.vmag)
        tex = f"neb_{n.id}.png"
        Image.fromarray(out).save(tex_dir / tex, optimize=True)
        rows.append({
            "id": n.id, "name": n.name, "aliases": n.aliases, "kind": KIND.get(str(s["otype"]), str(s["otype"])),
            "simbad_id": str(s["main_id"]).strip(), "ra_deg": round(place["ra"], 6), "dec_deg": round(place["dec"], 6),
            "dist_pc": round(dist, 1), "dist_ref": ref,
            "width_arcmin": round(place["width_arcmin"], 3), "height_arcmin": round(place["height_arcmin"], 3),
            "north_deg": place["north_deg"], "vmag": n.vmag, "peak": float(f"{peak:.5g}"), "texture": tex, "galaxy": 0,
            "credit": place["credit"], "licence": place["licence"], "source_url": place["source_url"],
            "description": n.description,
            "stars_masked": int(len(stars)), "astrometry_stars": fit["matched"], "astrometry_rms_px": fit.get("rms_px"),
        })
        print(f"  {n.name}: {w}x{h}, {dist:.0f} pc, placement fitted on {fit['matched']} stars "
              f"(rms {fit.get('rms_px')} px, moved {fit.get('shift_px')} px), peak {peak:.3g}")
    rows += build_galaxies(build_dir, info, refetch)
    t = pd.DataFrame(rows)
    return t, {"nebulae": len(NEBULAE), "galaxies": len(GALAXIES),
               "observatory_images": int(sum(bool(n.image) for n in NEBULAE))}
