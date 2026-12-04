"""Illustrative surfaces for the exoplanets, one per kind of world (planet_classes.py).

No exoplanet's surface has been seen, so each style is made from real Solar System terrain and
cloud bands, mixed so that no source is recognisable, and coloured for the kind of world:
  - rocky worlds: Mercury's and the Moon's terrain, mixed by solar_synth.synthesize (random
    turns of the sphere, domain warping, a noise mask). Temperate ones get a thin haze rim and
    nothing more: no oceans or continents are invented.
  - icy (cold) rocky worlds: Europa's, Ganymede's and Callisto's terrain, mixed the same way.
  - lava worlds: the rocky terrain darkened, with a glow map of molten cracks (ridged noise).
  - giants and Neptunes: the cloud bands of Jupiter, Saturn or Neptune, with the bands moved in
    latitude, the longitudes stirred by noise (turbulence), and a two-colour ramp for the kind:
    blue ice giants, pale hazy warm Neptunes, cream and brown cold Jupiters, white water clouds
    on warm giants (Sudarsky class II), dark hot Jupiters (class IV-V) and ultra-hot giants
    glowing on their night sides.
The engine gives each planet its own turn of its style's map and a slight tint, so planets of
one kind do not look identical. Geometric albedos are typical of each kind (Sudarsky et al. 2000
for the giants), for the brightness of the planets' points.

Writes textures/exo_<style>.jpg (and exo_<style>_glow.jpg) and exoplanet_styles.tsv, which maps
every planet_class to its style, with the map's mean colour (sRGB).
"""

import zlib
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import pandas as pd

from .net import cached, get
from .solar_maps import MAP_WIDTH, MapSource, _area_weights, _linear_to_srgb, _srgb_to_linear, load_mosaic, save_map
from .solar_synth import _Noise, _relative_luminance, _sample, _unit_vectors, mosaic_source, synthesize

TEXTURE_URL = "https://www.solarsystemscope.com/textures/download/"
CREDIT = ("illustrative surface: Solar System terrain and cloud bands (Solar System Scope, CC BY 4.0, "
          "and USGS mosaics), mixed and recoloured for the kind of world")


@dataclass(frozen=True)
class Style:
    kind: str                 # "terrain" (mixed surfaces) or "bands" (stirred cloud bands)
    sources: tuple[str, ...]  # Solar System bodies the map is made from
    dark: tuple[int, int, int]    # sRGB colour of the darkest terrain or bands
    bright: tuple[int, int, int]  # ... and of the brightest
    contrast: float = 1.0
    albedo: float = 0.3       # geometric albedo
    atmo: tuple[float, float, float, float] = (0.0, 0.0, 0.0, 0.0)  # rim colour and strength
    glow: str = ""            # "cracks" (lava) or "bands" (thermal glow of the night side)
    glow_color: tuple[int, int, int] = (255, 110, 40)
    glow_strength: float = 0.0
    zonal: float = 0.5        # bands: the share of the source's band profile (averaged along each
                              # latitude, so its storms and spots are gone) versus its local detail


STYLES = {
    "rock": Style("terrain", ("Mercury", "Moon"), (70, 64, 58), (176, 166, 152), 1.0, 0.12),
    "rock_hazy": Style("terrain", ("Mercury", "Moon"), (82, 72, 62), (186, 170, 150), 0.9, 0.15,
                       atmo=(0.75, 0.82, 0.95, 0.35)),
    "ice": Style("terrain", ("Europa", "Ganymede", "Callisto"), (120, 116, 112), (232, 230, 228), 1.0, 0.55),
    "lava": Style("terrain", ("Mercury", "Moon"), (28, 24, 22), (78, 68, 60), 1.0, 0.08,
                  glow="cracks", glow_color=(255, 105, 30), glow_strength=0.9),
    "ice_giant": Style("bands", ("Neptune",), (46, 82, 170), (150, 190, 240), 0.9, 0.4,
                       atmo=(0.35, 0.5, 1.0, 0.5), zonal=1.0),
    "neptune_temperate": Style("bands", ("Neptune",), (120, 175, 190), (196, 226, 230), 0.6, 0.45,
                               atmo=(0.6, 0.85, 0.95, 0.5), zonal=1.0),
    "neptune_warm": Style("bands", ("Neptune",), (150, 146, 132), (212, 206, 190), 0.6, 0.35,
                          atmo=(0.85, 0.82, 0.75, 0.4), zonal=1.0),
    "neptune_hot": Style("bands", ("Neptune",), (74, 64, 58), (132, 116, 102), 0.6, 0.12,
                         atmo=(0.7, 0.55, 0.45, 0.3), glow="bands", glow_color=(150, 40, 18), glow_strength=0.12,
                         zonal=1.0),
    "jovian": Style("bands", ("Jupiter",), (132, 92, 62), (236, 226, 206), 1.0, 0.5,
                    atmo=(0.95, 0.85, 0.7, 0.3)),
    "saturnian": Style("bands", ("Saturn",), (176, 150, 108), (232, 216, 180), 0.8, 0.45,
                       atmo=(0.95, 0.88, 0.7, 0.3)),
    "giant_warm": Style("bands", ("Saturn",), (186, 192, 204), (246, 246, 250), 0.5, 0.75,
                        atmo=(0.85, 0.9, 1.0, 0.35)),
    "giant_hot": Style("bands", ("Jupiter",), (24, 22, 30), (74, 62, 64), 0.6, 0.05,
                       atmo=(0.45, 0.4, 0.5, 0.25), glow="bands", glow_color=(140, 34, 16), glow_strength=0.15),
    "giant_ultrahot": Style("bands", ("Jupiter",), (40, 26, 22), (96, 64, 48), 0.6, 0.05,
                            atmo=(0.9, 0.5, 0.3, 0.3), glow="bands", glow_color=(255, 90, 36), glow_strength=0.6),
}

ROCKY_SIZES = ("small rocky world", "Earth-size world", "super-Earth")


def style_of(size: str, temp: str) -> str:
    """The style of a planet from its size and temperature classes; "" if no size class."""
    if size in ("sub-Earth", "Earth-size", "super-Earth"):
        return {"hot": "lava", "ultra-hot": "lava", "cold": "ice", "temperate": "rock_hazy"}.get(temp, "rock")
    if size in ("mini-Neptune", "Neptune-size"):
        return {"cold": "ice_giant", "temperate": "neptune_temperate", "hot": "neptune_hot",
                "ultra-hot": "neptune_hot"}.get(temp, "neptune_warm")
    if size in ("Saturn-size", "Jupiter-size", "super-Jupiter"):
        if temp == "ultra-hot":
            return "giant_ultrahot"
        if temp == "hot":
            return "giant_hot"
        if temp == "warm":
            return "giant_warm"
        return "saturnian" if size == "Saturn-size" else "jovian"
    return ""


def _band_source(path: Path) -> np.ndarray:
    """A full planet map's relative luminance (mean 1)."""
    bands, weight = load_mosaic(path, MapSource(url="", credit="", nodata="none"))
    return _relative_luminance(bands, weight)


def _ramp(rel: np.ndarray, style: Style) -> np.ndarray:
    """Linear RGB from relative brightness (mean 1): the style's dark colour two standard
    deviations below the mean, its bright colour two above, at full contrast."""
    t = np.clip(0.5 + 0.5 * style.contrast * (rel - 1.0) / max(float(np.std(rel)) * 2.0, 1e-6), 0.0, 1.0)
    dark = _srgb_to_linear(np.asarray(style.dark, dtype=np.float64) / 255.0)
    bright = _srgb_to_linear(np.asarray(style.bright, dtype=np.float64) / 255.0)
    return dark + (bright - dark) * t[..., None]


def stirred_bands(name: str, lum: np.ndarray, zonal: float, w: int = MAP_WIDTH) -> np.ndarray:
    """A source's cloud bands (relative luminance), moved in latitude, with wavy edges and
    streaks; `zonal` of it from the source's band profile, the rest from its local detail."""
    rng = np.random.default_rng(zlib.crc32(name.encode()))
    noise = _Noise(rng)
    v = _unit_vectors(w)
    lat = np.arcsin(np.clip(v[..., 2], -1.0, 1.0))
    lon = np.arctan2(v[..., 1], v[..., 0])
    # Bands: latitude moved by a smooth monotone function (a k-cycle sine, amplitude below 1/k),
    # hemispheres swapped at random.
    k = rng.uniform(2.0, 4.0)
    amp = rng.uniform(0.4, 0.8) / k
    src_lat = lat + amp * np.sin(k * lat + rng.uniform(0, 2 * np.pi)) * np.cos(lat)
    if rng.random() < 0.5:
        src_lat = -src_lat
    # Longitudes: a random turn plus turbulence that grows away from the equator's jets.
    offs = rng.random(4) * 100.0
    turb = noise.fbm(v * 3.0 + offs[0]) - 0.5
    src_lon = lon + rng.uniform(-np.pi, np.pi) + 1.2 * turb
    # Wavy band edges: latitude pushed by noise stretched along the bands.
    stretch = np.array([2.0, 2.0, 7.0])
    src_lat = src_lat + 0.12 * (noise.fbm(v * stretch + offs[1]) - 0.5) + 0.05 * (noise.fbm(v * 2.5 * stretch + offs[2]) - 0.5)
    src_lat = np.clip(src_lat, -np.pi / 2, np.pi / 2)
    d = np.stack([np.cos(src_lat) * np.cos(src_lon), np.cos(src_lat) * np.sin(src_lon), np.sin(src_lat)], axis=2)
    profile = lum.mean(axis=1)  # each latitude's mean
    rows = np.clip((0.5 - src_lat / np.pi) * lum.shape[0] - 0.5, 0, lum.shape[0] - 1)
    r0 = np.floor(rows).astype(int)
    r1 = np.minimum(r0 + 1, lum.shape[0] - 1)
    zonal_rel = profile[r0] * (1 - (rows - r0)) + profile[r1] * (rows - r0)
    rel = zonal * zonal_rel + (1.0 - zonal) * _sample(lum, d)
    # Streaks along the bands.
    rel = rel * (1.0 + 0.06 * (noise.fbm(v * np.array([3.0, 3.0, 24.0]) + offs[3]) - 0.5))
    area = np.broadcast_to(_area_weights(rel.shape[0]), rel.shape)
    return rel / float((rel * area).sum() / area.sum())


def lava_cracks(name: str, w: int = MAP_WIDTH) -> np.ndarray:
    """Molten cracks, 0..1: the ridges of 3D noise, thinned and broken up."""
    rng = np.random.default_rng(zlib.crc32((name + " cracks").encode()))
    noise = _Noise(rng)
    v = _unit_vectors(w)
    ridge = 1.0 - np.abs(2.0 * noise.fbm(v * 5.0 + rng.random(3) * 100.0) - 1.0)
    cracks = np.clip((ridge - 0.94) / 0.05, 0.0, 1.0) ** 1.5
    pools = np.clip((noise.fbm(v * 2.0 + rng.random(3) * 100.0) - 0.5) / 0.15, 0.0, 1.0)
    return cracks * (0.3 + 0.7 * pools)


def build_style(name: str, style: Style, sources: dict, w: int = MAP_WIDTH) -> tuple[np.ndarray, np.ndarray | None]:
    """The style's linear-RGB day map and its glow map (or None)."""
    if style.kind == "terrain":
        mixed = synthesize("exo " + name, {s: sources[s] for s in style.sources}, (255, 255, 255), 1.0, w,
                           samples_per_source=max(2, 12 // len(style.sources)))
        rel = mixed[..., 0] / _srgb_to_linear(1.0)
    else:
        rel = stirred_bands("exo " + name, sources[style.sources[0]][0], style.zonal, w)
    day = _ramp(rel, style)
    glow = None
    if style.glow == "cracks":
        c = lava_cracks(name, w)
        day = day * (1.0 - 0.6 * c[..., None])  # the crust over the cracks is darker
        glow = c[..., None] * _srgb_to_linear(np.asarray(style.glow_color) / 255.0)
    elif style.glow == "bands":
        t = np.clip(0.6 + 0.4 * (rel - 1.0) / max(float(np.std(rel)) * 2.0, 1e-6), 0.2, 1.0)
        glow = t[..., None] * _srgb_to_linear(np.asarray(style.glow_color) / 255.0)
    return day, glow


def _sources(styles: dict, raw: Path, refetch: bool) -> dict:
    """(relative luminance, trust) of every source body the styles use."""
    textures, maps = raw / "textures", raw / "maps"
    full = {"Mercury": "2k_mercury.jpg", "Moon": "2k_moon.jpg", "Jupiter": "2k_jupiter.jpg",
            "Saturn": "2k_saturn.jpg", "Neptune": "2k_neptune.jpg"}
    out = {}
    for name in sorted({s for st in styles.values() for s in st.sources}):
        if name in full:
            path = cached(textures / full[name], lambda f=full[name]: get(TEXTURE_URL + f, timeout=300), refetch)
            lum = _band_source(path)
            out[name] = (lum, np.ones_like(lum))
        else:
            out[name] = mosaic_source(name, maps, refetch, max_lat=90.0)
    return out


def style_table(classes) -> pd.DataFrame:
    """One row per planet_class: its style, maps and look."""
    rows = []
    for cls in sorted({c for c in classes if isinstance(c, str) and c}):
        size, temp = split_class(cls)
        name = style_of(size, temp)
        if not name:
            continue
        st = STYLES[name]
        rows.append({"planet_class": cls, "style": name, "texture": f"exo_{name}.jpg",
                     "glow_texture": f"exo_{name}_glow.jpg" if st.glow else "", "glow": st.glow_strength,
                     "albedo": st.albedo, "atmo_r": st.atmo[0], "atmo_g": st.atmo[1], "atmo_b": st.atmo[2],
                     "atmo": st.atmo[3]})
    return pd.DataFrame(rows)


def split_class(cls: str) -> tuple[str, str]:
    """(size class, temperature class) back from a planet_class name."""
    from .planet_classes import GIANT, ROCKY, TEMP_EDGES

    temps = [t for _, t in TEMP_EDGES]
    temp = next((t for t in temps if cls.startswith(t + " ")), "")
    rest = cls[len(temp) + 1:] if temp else cls
    if rest == "lava world":
        return "super-Earth", temp or "hot"
    if rest == "ice giant":
        return "Neptune-size", "cold"
    sizes = {v: k for k, v in ROCKY.items()} | {v: k for k, v in GIANT.items()} | {
        "mini-Neptune": "mini-Neptune", "Neptune": "Neptune-size"}
    return sizes.get(rest, ""), temp


def build(build_dir: Path, raw: Path, classes, refetch: bool = False) -> dict:
    """Writes the style maps into build_dir/textures and exoplanet_styles.tsv; returns stats."""
    table = style_table(classes)
    out = build_dir / "textures"
    out.mkdir(parents=True, exist_ok=True)
    used = {n: STYLES[n] for n in sorted(set(table["style"]))}
    sources = _sources(used, raw, refetch)
    mean = {}
    for name, st in used.items():
        print(f"  exoplanet style {name} ...", flush=True)
        day, glow = build_style(name, st, sources)
        save_map(day, out / f"exo_{name}.jpg")
        if glow is not None:
            save_map(glow, out / f"exo_{name}_glow.jpg")
        area = _area_weights(day.shape[0])[:, :, None]
        srgb = _linear_to_srgb((day * area).sum(axis=(0, 1)) / (area.sum() * day.shape[1]))
        mean[name] = tuple(int(round(float(c) * 255)) for c in srgb)
    for k, col in enumerate(("color_r", "color_g", "color_b")):
        table[col] = [mean[n][k] for n in table["style"]]
    table.to_csv(build_dir / "exoplanet_styles.tsv", sep="\t", index=False, float_format="%.4g")
    return {"styles": len(used), "classes": len(table)}
