"""Shape models of small irregular bodies, converted to one simple mesh format.

Each source (spacecraft stereophotoclinometry, limb fits, radar inversions) is read in its own
format and written as a Wavefront OBJ in the body-fixed frame: kilometres, x toward the prime
meridian, z toward the north (spin) pole, y completing a right-handed frame (90 deg east), so
the frame matches the body's rotation model; triangles wound counter-clockwise seen from
outside, vertices numbered from 1. Formats read:
  - "plate": a count line (vertices, plates), vertex rows (x y z ...), then plate rows of
    zero-based vertex indices (Thomas 2018 Saturn moons; the Stardust Wild 2 model);
  - "vertfacet": Gaskell's vertex-facet tables (numbered vertex rows, a facet count, numbered
    facets of one-based indices);
  - "grid_latlon" / "grid_lonlat": radius on a latitude-longitude grid (Thomas; Stooke), with
    longitudes positive east or west as the source states (Stooke: west for planetary
    satellites, east for asteroids and comets, as the IAU recommends);
  - "obj": Wavefront OBJ (radar models, DART, Hayabusa2, New Horizons), and the radar tables
    that use its v/f rows;
  - "vrml": VRML IndexedFaceSet (Rosetta, Deep Impact).
Triangles are turned outward if the mesh's signed volume is negative; unused vertices and
degenerate triangles are dropped.
"""

import math
import re
from dataclasses import dataclass
from pathlib import Path

import numpy as np

from .net import cached, get

PSI = "https://sbnarchive.psi.edu/pds4/"
UMD = "https://pdssbn.astro.umd.edu/holdings/"
THOMAS_SATS = PSI + "cassini/saturn_satellite_shape_models_V1_0/data/"
THOMAS = PSI + "non_mission/ast-sat.thomas.shape-models_V1_0/data/"
STOOKE = PSI + "non_mission/small_bodies.stooke.shape-models/data/"
RADAR = PSI + "non_mission/compil.ast.radar.shape-models/data/"


def slug(name: str) -> str:
    """A body's id and file stem: lower case, runs of other characters as one underscore."""
    return re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")


@dataclass(frozen=True)
class ShapeSource:
    url: str
    fmt: str            # plate, vertfacet, grid_latlon, grid_lonlat, obj, vrml
    credit: str
    west: bool = False  # grid longitudes positive west
    scale: float = 1.0  # source units to km
    cache: str = ""     # cached file name (default: the URL's)


def _thomas_sat(name: str) -> ShapeSource:
    return ShapeSource(THOMAS_SATS + f"{name.lower()}_30k_plt.tab", "plate",
                       "Thomas et al. 2018 (Cassini ISS), PDS Small Bodies Node")


def _stooke(file: str, west: bool) -> ShapeSource:
    return ShapeSource(STOOKE + file, "grid_lonlat", "Stooke (Voyager / Giotto / Vega), PDS Small Bodies Node", west=west)


def _gaskell(path: str, cache: str, mission: str) -> ShapeSource:
    return ShapeSource(PSI + "non_mission/" + path, "vertfacet", f"Gaskell ({mission}), PDS Small Bodies Node",
                       cache=cache)


def _radar(file: str, who: str) -> ShapeSource:
    return ShapeSource(RADAR + file, "obj", f"{who} (radar), PDS Small Bodies Node")


SHAPES = {
    # Saturn's small moons (Cassini).
    **{n: _thomas_sat(n) for n in ("Pan", "Atlas", "Daphnis", "Prometheus", "Pandora", "Janus", "Epimetheus",
                                   "Telesto", "Calypso", "Helene", "Hyperion")},
    "Phoebe": _gaskell("gaskell.phoebe.shape-model/data/phoebe_ver64q.tab", "phoebe_ver64q.tab", "Cassini ISS"),
    # Mars' moons.
    "Phobos": _gaskell("gaskell.phobos.shape-model/data/phobos_ver64q.tab", "phobos_ver64q.tab", "Viking, Mars Express"),
    # Thomas's satellite grids use west longitudes (stated for Stooke's; assumed here).
    "Deimos": ShapeSource(THOMAS + "m2deimos.tab", "grid_latlon", "Thomas (Viking), PDS Small Bodies Node", west=True),
    # Inner moons of Jupiter and Neptune (Voyager, Galileo).
    "Amalthea": _stooke("j5amalthea.tab", True),
    "Thebe": _stooke("j14thebe.tab", True),
    "Larissa": _stooke("n7larissa.tab", True),
    "Proteus": _stooke("n8proteus.tab", True),
    # Asteroids visited by spacecraft.
    "Eros": _gaskell("gaskell.ast-eros.shape-model_V1_1/data/vertex/ver64q.tab", "eros_ver64q.tab", "NEAR MSI"),
    "Itokawa": _gaskell("gaskell.ast-itokawa.shape-model_V1_1/data/vertex/ver64q.tab", "itokawa_ver64q.tab",
                        "Hayabusa AMICA"),
    "Ida": ShapeSource(THOMAS + "243ida.tab", "grid_latlon", "Thomas (Galileo SSI), PDS Small Bodies Node"),
    "Gaspra": ShapeSource(THOMAS + "951gaspra.tab", "grid_latlon", "Thomas (Galileo SSI), PDS Small Bodies Node"),
    "Mathilde": ShapeSource(THOMAS + "253mathilde.tab", "grid_latlon", "Thomas (NEAR MSI), PDS Small Bodies Node"),
    "Lutetia": ShapeSource(UMD + "ro-a-osinac_osiwac-5-lutetia-shape-v1.0/data/lutetia_025k_cart.wrl", "vrml",
                           "Rosetta OSIRIS (Sierks et al. 2011), PDS Small Bodies Node"),
    "Steins": ShapeSource(UMD + "ro-a-osinac_osiwac-5-steins-shape-v1.0/data/steins_cart.wrl", "vrml",
                          "Rosetta OSIRIS (Jorda et al. 2012), PDS Small Bodies Node"),
    "Ryugu": ShapeSource("https://data.darts.isas.jaxa.jp/pub/hayabusa2/paper/Watanabe_2019/SHAPE_SFM_49k_v20180804.obj",
                         "obj", "Hayabusa2 ONC (Watanabe et al. 2019), JAXA DARTS", cache="ryugu_49k.obj"),
    "Didymos": ShapeSource(UMD + "pds4-dart_shapemodel:data_derived_didymos_model_v003-v1.0/"
                           "didymos_g_9309mm_spc_obj_0000n00000_v003.obj", "obj",
                           "DART DRACO (Daly et al.), PDS Small Bodies Node", cache="didymos_v003.obj"),
    "Dimorphos": ShapeSource(UMD + "pds4-dart_shapemodel:data_derived_dimorphos_model_v004-v1.0/"
                             "dimorphos_g_1940mm_spc_obj_0000n00000_v004.obj", "obj",
                             "DART DRACO (Daly et al.), PDS Small Bodies Node", cache="dimorphos_v004.obj"),
    # Asteroids imaged by radar.
    "Bennu": ShapeSource(PSI + "non_mission/ast-bennu.radar.shape-model_V1_1/data/101955bennu.tab", "obj",
                         "Nolan et al. 2013 (radar), PDS Small Bodies Node"),
    "Apophis": ShapeSource(PSI + "non_mission/gbo.ast-apophis.jpl.radar.shape_model_v1.0/data/apophis_v233s7.obj", "obj",
                           "Brozovic et al. 2018 (radar), PDS Small Bodies Node"),
    "Toutatis": _radar("4179toutatis.tab", "Hudson & Ostro 1995"),
    "Geographos": _radar("1620geographos.tab", "Hudson & Ostro 1999"),
    "Castalia": _radar("4769castalia.tab", "Hudson & Ostro 1994"),
    "Golevka": _radar("6489golevka.tab", "Hudson et al. 2000"),
    "Kleopatra": _radar("216kleopatra.tab", "Ostro et al. 2000"),
    # Comets.
    "1P/Halley": _stooke("1682q1halley.tab", False),
    "9P/Tempel 1": ShapeSource(UMD + "dif-c-hriv_its_mri-5-tempel1-shape-v2.0/data/tempel1_2012_cart.wrl", "vrml",
                            "Deep Impact / Stardust-NExT (Thomas et al. 2013), PDS Small Bodies Node"),
    "103P/Hartley 2": ShapeSource(UMD + "dif-c-hriv_mri-5-hartley2-shape-v1.0/data/hartley2_2012_cart.wrl", "vrml",
                             "EPOXI (Thomas et al. 2013), PDS Small Bodies Node"),
    "81P/Wild 2": ShapeSource(UMD + "sdu-c-navcam-5-wild2-shape-model-v2.1/data/wild2_cart_full.tab", "plate",
                          "Stardust NAVCAM (Kirk et al.), PDS Small Bodies Node", scale=0.001),
    "67P/Churyumov-Gerasimenko": ShapeSource(UMD + "ro-c-multi-5-67p-shape-v2.0/data/triplate/spg_dlr/shap4s/"
                                         "cg_dlr_spg_shap4s_050k.wrl", "vrml",
                                         "Rosetta OSIRIS (Preusker et al. 2017), PDS Small Bodies Node"),
    # The Kuiper belt.
    "Arrokoth": ShapeSource(UMD + "pds4-nh_derived:arrokoth_shapemodel_porter2024-v1.0/arrokoth_porter_2024_v01.obj",
                            "obj", "New Horizons (Porter et al. 2024), PDS Small Bodies Node"),
}


# ---- readers: each returns (vertices (n, 3) in source units, triangles (m, 3) zero-based) ----

def _numeric_rows(text: str) -> list[list[str]]:
    return [ln.split() for ln in text.splitlines() if ln.strip() and not ln.lstrip().startswith(("#", ";"))]


def read_plate(text: str) -> tuple[np.ndarray, np.ndarray]:
    rows = _numeric_rows(text)
    nv, nf = int(rows[0][0]), int(rows[0][1])
    v = np.array([[float(x) for x in r[:3]] for r in rows[1:1 + nv]])
    f = np.array([[int(x) for x in r[:3]] for r in rows[1 + nv:1 + nv + nf]])
    return v, f


def read_vertfacet(text: str) -> tuple[np.ndarray, np.ndarray]:
    rows = _numeric_rows(text)
    nv = int(rows[0][0])
    v = np.array([[float(x) for x in r[1:4]] for r in rows[1:1 + nv]])
    rest = rows[1 + nv:]
    if len(rest[0]) == 1:  # the facet count on its own line
        rest = rest[1:]
    nf = int(rows[0][1]) if len(rows[0]) > 1 else len(rest)
    f = np.array([[int(x) for x in r[1:4]] for r in rest[:nf]]) - 1
    return v, f


def read_obj(text: str) -> tuple[np.ndarray, np.ndarray]:
    v, f = [], []
    for ln in text.splitlines():
        p = ln.split()
        if not p:
            continue
        if p[0] == "v":
            v.append([float(x) for x in p[1:4]])
        elif p[0] == "f":
            idx = [int(x.split("/")[0]) for x in p[1:]]
            idx = [i - 1 if i > 0 else len(v) + i for i in idx]
            f.extend([idx[0], idx[k], idx[k + 1]] for k in range(1, len(idx) - 1))
    return np.array(v), np.array(f)


def read_vrml(text: str) -> tuple[np.ndarray, np.ndarray]:
    text = re.sub(r"#[^\n]*", "", text)
    pts = re.search(r"point\s*\[(.*?)\]", text, re.S)
    idx = re.search(r"coordIndex\s*\[(.*?)\]", text, re.S)
    if not pts or not idx:
        raise ValueError("no IndexedFaceSet in the VRML file")
    v = np.array([float(x) for x in pts.group(1).replace(",", " ").split()]).reshape(-1, 3)
    f, poly = [], []
    for x in idx.group(1).replace(",", " ").split():
        i = int(x)
        if i < 0:
            f.extend([poly[0], poly[k], poly[k + 1]] for k in range(1, len(poly) - 1))
            poly = []
        else:
            poly.append(i)
    if len(poly) >= 3:
        f.extend([poly[0], poly[k], poly[k + 1]] for k in range(1, len(poly) - 1))
    return v, np.array(f)


def read_grid(text: str, lon_first: bool, west: bool) -> tuple[np.ndarray, np.ndarray]:
    """A radius grid -> a closed mesh: one vertex per grid point, one at each pole."""
    rows = np.array([[float(x) for x in r[:3]] for r in _numeric_rows(text)])
    lon, lat = (rows[:, 0], rows[:, 1]) if lon_first else (rows[:, 1], rows[:, 0])
    lon = np.round(np.mod(lon, 360.0), 6)
    r = rows[:, 2]
    lats = np.unique(lat)
    lons = np.unique(lon)
    inner = lats[(lats > -90.0) & (lats < 90.0)]
    grid = {}
    for la, lo, rr in zip(lat, lon, r):
        grid[(la, lo)] = rr
    sign = -1.0 if west else 1.0

    def point(la: float, lo: float, rr: float) -> list[float]:
        a, b = math.radians(la), math.radians(sign * lo)
        return [rr * math.cos(a) * math.cos(b), rr * math.cos(a) * math.sin(b), rr * math.sin(a)]

    v = []
    south = float(np.mean(r[lat == -90.0])) if (lat == -90.0).any() else None
    north = float(np.mean(r[lat == 90.0])) if (lat == 90.0).any() else None
    if south is None or north is None:
        raise ValueError("grid without pole rows")
    v.append(point(-90.0, 0.0, south))
    for la in inner:
        for lo in lons:
            v.append(point(la, lo, grid[(la, lo)]))
    v.append(point(90.0, 0.0, north))
    n, m = len(inner), len(lons)
    at = lambda i, j: 1 + i * m + (j % m)  # noqa: E731
    f = []
    for j in range(m):
        f.append([0, at(0, j + 1), at(0, j)])
        f.append([len(v) - 1, at(n - 1, j), at(n - 1, j + 1)])
    for i in range(n - 1):
        for j in range(m):
            a, b, c, d = at(i, j), at(i, j + 1), at(i + 1, j + 1), at(i + 1, j)
            f.extend([[a, b, c], [a, c, d]])
    return np.array(v), np.array(f)


def read_shape(path: Path, src: ShapeSource) -> tuple[np.ndarray, np.ndarray]:
    text = path.read_text(errors="replace")
    if src.fmt == "plate":
        v, f = read_plate(text)
    elif src.fmt == "vertfacet":
        v, f = read_vertfacet(text)
    elif src.fmt == "obj":
        v, f = read_obj(text)
    elif src.fmt == "vrml":
        v, f = read_vrml(text)
    elif src.fmt in ("grid_latlon", "grid_lonlat"):
        v, f = read_grid(text, src.fmt == "grid_lonlat", src.west)
    else:
        raise ValueError(f"unknown shape format {src.fmt}")
    return v * src.scale, f


# ---- cleaning and statistics ----------------------------------------------------------------

def signed_volume(v: np.ndarray, f: np.ndarray) -> float:
    a, b, c = v[f[:, 0]], v[f[:, 1]], v[f[:, 2]]
    return float(np.einsum("ij,ij->i", a, np.cross(b, c)).sum() / 6.0)


def clean(v: np.ndarray, f: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Drops degenerate triangles and unused vertices; winds the triangles outward."""
    f = f[(f[:, 0] != f[:, 1]) & (f[:, 1] != f[:, 2]) & (f[:, 0] != f[:, 2])]
    used = np.unique(f)
    remap = np.full(len(v), -1)
    remap[used] = np.arange(len(used))
    v, f = v[used], remap[f]
    if signed_volume(v, f) < 0:
        f = f[:, ::-1]
    return v, f


def shape_stats(v: np.ndarray, f: np.ndarray) -> dict:
    """Volume-equivalent radius and the half-extents along the body axes (km)."""
    vol = signed_volume(v, f)
    ext = (v.max(axis=0) - v.min(axis=0)) / 2.0
    return {"radius_km": (3.0 * vol / (4.0 * math.pi)) ** (1.0 / 3.0), "shape_a_km": float(ext[0]),
            "shape_b_km": float(ext[1]), "shape_c_km": float(ext[2]), "vertices": len(v), "triangles": len(f)}


def write_obj(v: np.ndarray, f: np.ndarray, out: Path, comment: str) -> None:
    lines = [f"# {comment}", "# km, body-fixed: x prime meridian, z north pole; counter-clockwise outward"]
    lines += [f"v {x:.6g} {y:.6g} {z:.6g}" for x, y, z in v]
    lines += [f"f {a + 1} {b + 1} {c + 1}" for a, b, c in f]
    out.write_text("\n".join(lines) + "\n")


def build_shape(name: str, raw: Path, out_dir: Path, refetch: bool) -> tuple[str, dict]:
    """Downloads (cached) and converts the shape model of one body; returns its file and stats."""
    src = SHAPES[name]
    path = cached(raw / (src.cache or src.url.rsplit("/", 1)[1]), lambda: get(src.url, timeout=600), refetch)
    v, f = clean(*read_shape(path, src))
    file = f"{slug(name)}.obj"
    write_obj(v, f, out_dir / file, f"{name}: {src.credit}")
    return file, shape_stats(v, f)
