"""Illustrative surfaces for the trans-Neptunian dwarf planets, which no spacecraft has imaged.

Pluto and Triton are the only bodies of their kind seen up close, so the terrain of each is
mixed from theirs:
  - twelve samples of the real mosaics (six of each), each on the sphere turned by its own
    random rotation, so no source sits where it was and every point has imaged terrain;
  - the directions bent by a little 3D noise (domain warping), so the terrain is not simply
    recognisable as Pluto's or Triton's;
  - the samples blended by a smooth 3D noise mask (which favours one sample at a time, so the
    terrains mix as regions, not as a uniform average), and only where each sample's source was
    imaged in detail (for Triton, its southern hemisphere) and not stretched near its poles;
  - the result's brightness variation, relative to its mean, scaled by the body's contrast and
    tinted to its photometric mean colour.

Everything is computed on unit vectors, so the maps have no seam at longitude 180 and no
pinching at the poles. Each body's random numbers come from its name: the maps are the same
on every build. The engine labels these surfaces as illustrative.
"""

import zlib
from pathlib import Path

import numpy as np

from .solar_maps import MAP_WIDTH, MOON_MAPS, _area_weights, _srgb_to_linear, load_mosaic, mosaic_path, save_map

# Bodies given an illustrative surface, with the contrast of their brightness variations
# relative to Pluto's and Triton's (Eris's 0.96 albedo implies a nearly uniform frost cover).
SYNTHETIC = {"Eris": 0.45, "Makemake": 0.8, "Haumea": 0.6, "Gonggong": 0.9, "Quaoar": 0.85,
             "Orcus": 0.75, "Sedna": 0.9}
SOURCES = ("Pluto", "Triton")
# Northernmost latitude (deg) of each source's detailed terrain: north of about 0 deg, Triton's
# "GlobalFill" mosaic is smooth low-resolution fill with a hard outline, not terrain.
SOURCE_MAX_LAT = {"Pluto": 90.0, "Triton": 0.0}
CREDIT = "surface map synthesized from Pluto (New Horizons) and Triton (Voyager 2) terrain"

SAMPLES_PER_SOURCE = 6  # enough that some sample has imaged terrain almost everywhere
WARP = 0.06          # domain warp, radians (about 3.5 deg)
MASK_SCALE = 2.2     # noise frequency of the blend mask (features about a quarter of the globe)
MASK_SHARPNESS = 18.0


def _unit_vectors(w: int) -> np.ndarray:
    h = w // 2
    lon = -np.pi + (np.arange(w) + 0.5) * (2 * np.pi / w)
    lat = np.pi / 2 - (np.arange(h) + 0.5) * (np.pi / h)
    cl = np.cos(lat)[:, None]
    return np.stack([cl * np.cos(lon)[None, :], cl * np.sin(lon)[None, :], np.broadcast_to(np.sin(lat)[:, None], (h, w))],
                    axis=2)


class _Noise:
    """Smooth 3D value noise and its fractal sum, from a random lattice."""

    def __init__(self, rng: np.random.Generator):
        self.table = rng.random(1 << 16)

    def value(self, p: np.ndarray) -> np.ndarray:
        i = np.floor(p).astype(np.int64)
        f = p - i
        u = f * f * (3.0 - 2.0 * f)
        out = np.zeros(p.shape[:-1])
        for dx in (0, 1):
            for dy in (0, 1):
                for dz in (0, 1):
                    hsh = ((i[..., 0] + dx) * 73856093) ^ ((i[..., 1] + dy) * 19349663) ^ ((i[..., 2] + dz) * 83492791)
                    v = self.table[hsh & 0xFFFF]
                    wx = u[..., 0] if dx else 1 - u[..., 0]
                    wy = u[..., 1] if dy else 1 - u[..., 1]
                    wz = u[..., 2] if dz else 1 - u[..., 2]
                    out += v * wx * wy * wz
        return out

    def fbm(self, p: np.ndarray, octaves: int = 5) -> np.ndarray:
        total, amp, norm = np.zeros(p.shape[:-1]), 1.0, 0.0
        for _ in range(octaves):
            total += amp * self.value(p)
            norm += amp
            amp *= 0.5
            p = p * 2.03 + 17.1
        return total / norm  # about 0..1, mean 0.5


def _random_rotation(rng: np.random.Generator) -> np.ndarray:
    q, r = np.linalg.qr(rng.normal(size=(3, 3)))
    q = q * np.sign(np.diag(r))
    if np.linalg.det(q) < 0:
        q[:, 0] = -q[:, 0]
    return q


def _sample(img: np.ndarray, d: np.ndarray) -> np.ndarray:
    """Bilinear lookup of an equirectangular map (h, w, ...) in directions d (..., 3)."""
    h, w = img.shape[:2]
    lon = np.arctan2(d[..., 1], d[..., 0])
    lat = np.arcsin(np.clip(d[..., 2], -1.0, 1.0))
    x = (lon + np.pi) / (2 * np.pi) * w - 0.5
    y = np.clip((np.pi / 2 - lat) / np.pi * h - 0.5, 0, h - 1)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    fx, fy = x - x0, y - y0
    x0, x1 = x0 % w, (x0 + 1) % w
    y1 = np.minimum(y0 + 1, h - 1)
    if img.ndim == 3:
        fx, fy = fx[..., None], fy[..., None]
    return ((img[y0, x0] * (1 - fx) + img[y0, x1] * fx) * (1 - fy) + (img[y1, x0] * (1 - fx) + img[y1, x1] * fx) * fy)


def _feathered(weight: np.ndarray, passes: int = 3) -> np.ndarray:
    """Trust in a source: its imaged fraction, blurred (wrapping in longitude) and pulled inside
    the imaged area, so a sample fades out before its coverage ends instead of cutting off."""
    h, w = weight.shape
    r = max(1, w // 180)  # each pass about 2 deg wide
    k = 2 * r + 1
    a = weight.astype(np.float64)
    for _ in range(passes):
        a = sum(np.roll(a, s, axis=1) for s in range(-r, r + 1)) / k
        pad = np.pad(a, ((r, r), (0, 0)), mode="edge")
        a = sum(pad[s : s + h] for s in range(k)) / k
    t = np.clip((a - 0.55) / 0.4, 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def _relative_luminance(bands: np.ndarray, weight: np.ndarray) -> np.ndarray:
    """Brightness relative to the imaged surface's area-weighted mean."""
    lum = bands @ np.array([0.2126, 0.7152, 0.0722]) if bands.shape[2] == 3 else bands[..., 0]
    area = _area_weights(lum.shape[0]) * weight
    return lum / max(float((lum * area).sum() / area.sum()), 1e-6)


def synthesize(name: str, sources: dict[str, tuple[np.ndarray, np.ndarray]], mean_srgb: tuple[int, int, int],
               contrast: float, w: int = MAP_WIDTH, samples_per_source: int = SAMPLES_PER_SOURCE) -> np.ndarray:
    """The linear-RGB map (w/2, w, 3) of one body from the sources' (relative luminance, trust),
    every source in `sources` sampled samples_per_source times."""
    rng = np.random.default_rng(zlib.crc32(name.encode()))
    noise = _Noise(rng)
    v = _unit_vectors(w)
    num = np.zeros(v.shape[:2])
    den = np.zeros(v.shape[:2])
    # Bend the directions a little (one warp for all samples; each then turns the sphere its own way).
    offs = rng.random(3) * 100.0
    warp = np.stack([noise.fbm(v * 4.0 + offs[j]) - 0.5 for j in range(3)], axis=2)
    bent = v + warp * (2.0 * WARP)
    bent /= np.linalg.norm(bent, axis=2, keepdims=True)
    for src in tuple(sources) * samples_per_source:
        lum, weight = sources[src]
        d = bent @ _random_rotation(rng).T
        # Trust a sample where its source was imaged, and not in the stretched polar rows.
        trust = _sample(weight, d) * np.clip((0.93 - np.abs(d[..., 2])) / 0.2, 0.0, 1.0)
        mask = np.exp(MASK_SHARPNESS * noise.fbm(v * MASK_SCALE + rng.random(3) * 100.0, octaves=4))
        s = mask * trust + 1e-9
        num += s * _sample(lum, d)
        den += s
    rel = num / den
    rel = np.where(den > 1e-6, rel, 1.0)
    rel = np.maximum(1.0 + contrast * (rel - 1.0), 0.05)
    area = np.broadcast_to(_area_weights(rel.shape[0]), rel.shape)
    rel /= float((rel * area).sum() / area.sum())
    target = _srgb_to_linear(np.asarray(mean_srgb, dtype=np.float64) / 255.0)
    return rel[..., None] * target


def mosaic_source(src: str, raw: Path, refetch: bool, max_lat: float | None = None) -> tuple[np.ndarray, np.ndarray]:
    """One body's mosaic as a synthesis source: (relative luminance, trust), trusted only where
    imaged and south of max_lat (default SOURCE_MAX_LAT, else 90 deg)."""
    bands, weight = load_mosaic(mosaic_path(src, raw, refetch), MOON_MAPS[src])
    h = weight.shape[0]
    lat = 90.0 - (np.arange(h) + 0.5) * 180.0 / h
    top = max_lat if max_lat is not None else SOURCE_MAX_LAT.get(src, 90.0)
    north = np.clip((top - lat) / 10.0, 0.0, 1.0)[:, None]  # fade over 10 deg
    return _relative_luminance(bands, weight), _feathered(weight * (north >= 1.0)) * north


def build_synthetic_maps(names: list[str], raw: Path, out_dir: Path, colors: dict, refetch: bool) -> dict[str, str]:
    """Writes the illustrative maps of the given bodies; returns {name: file}."""
    wanted = [n for n in names if n in SYNTHETIC]
    if not wanted:
        return {}
    sources = {src: mosaic_source(src, raw, refetch) for src in SOURCES}
    files = {}
    for n in wanted:
        print(f"  illustrative map of {n} ...", flush=True)
        file = f"{n.lower()}_map.jpg"
        save_map(synthesize(n, sources, colors[n], SYNTHETIC[n]), out_dir / file)
        files[n] = file
    return files
