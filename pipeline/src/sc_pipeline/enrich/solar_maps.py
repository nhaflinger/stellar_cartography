"""Global image maps of the moons and minor bodies, from the mission mosaics.

Each source is a simple cylindrical (equirectangular) mosaic in planetocentric, east-positive
longitude, as the USGS Astrogeology Science Center and JPL publish them. The build gets a
JPEG of at most MAP_WIDTH x MAP_WIDTH/2 pixels with longitude -180 deg at its left edge (the
engine's convention), from these steps:
  - longitude: the left edge is read from the GeoTIFF tie point (USGS mosaics start at either
    -180 or 0 deg east); JPL's maps start at -180.
  - unimaged areas (the mosaics' no-data value, or JPL's black or white fill) are given the
    mean of the imaged surface, with the edge feathered over the downsampling, rather than
    painted in.
  - colour: each band is scaled so that the map's area-weighted mean is the body's mean colour
    from colour photometry (MEAN_COLOR), keeping its brightness variations. That tints a
    greyscale mosaic (most are: the cameras' clear filter) and balances Triton's colour mosaic,
    whose filters were not the eye's. Io's colour mosaic is used as it is.

Titan is left out on purpose: its surface maps are taken in the near infrared, through haze
that hides the surface from the eye; it is shown as its orange haze.
"""

from dataclasses import dataclass
from pathlib import Path

import numpy as np

from .net import cached, get

USGS = "https://planetarymaps.usgs.gov/mosaic/"
JPL_TMAPS = "https://space.jpl.nasa.gov/tmaps/pix/"
PHOTOJOURNAL = "https://assets.science.nasa.gov/content/dam/science/psd/photojournal/pia/"
MAP_WIDTH = 2048


@dataclass(frozen=True)
class MapSource:
    url: str
    credit: str
    nodata: str = "zero"  # "zero" (exact 0 in every band), "black" or "white" (JPEG fill), "none"
    balance: bool = True  # scale the bands to the photometric mean colour (see the notes)


MOON_MAPS = {
    "Io": MapSource(USGS + "Io_GalileoSSI-Voyager_Global_Mosaic_ClrMerge_1km.tif",
                    "USGS Astrogeology: Galileo SSI / Voyager colour mosaic", balance=False),
    "Europa": MapSource(USGS + "Europa_Voyager_GalileoSSI_global_mosaic_500m.tif",
                        "USGS Astrogeology: Voyager / Galileo SSI mosaic"),
    "Ganymede": MapSource(USGS + "Ganymede_Voyager_GalileoSSI_global_mosaic_1km.tif",
                          "USGS Astrogeology: Voyager / Galileo SSI mosaic"),
    "Callisto": MapSource(USGS + "Callisto_Voyager_GalileoSSI_global_mosaic_1km.tif",
                          "USGS Astrogeology: Voyager / Galileo SSI mosaic"),
    "Mimas": MapSource(PHOTOJOURNAL + "pia17/pia17214/PIA17214.jpg",
                       "NASA/JPL-Caltech/Space Science Institute: Cassini ISS map (PIA17214)", "none"),
    "Enceladus": MapSource(USGS + "Enceladus_Cassini_mosaic_global_110m.tif", "USGS Astrogeology: Cassini ISS mosaic"),
    "Tethys": MapSource(USGS + "Tethys_Cassini_mosaic_global_293m.tif", "USGS Astrogeology: Cassini ISS mosaic"),
    "Dione": MapSource(USGS + "Dione_Cassini_Voyager_mosaic_global_154m.tif",
                       "USGS Astrogeology: Cassini ISS / Voyager mosaic"),
    "Rhea": MapSource(USGS + "Rhea_Cassini_Voyager_mosaic_global_417m.tif",
                      "USGS Astrogeology: Cassini ISS / Voyager mosaic"),
    "Iapetus": MapSource(USGS + "Iapetus_Cassini_Voyager_mosaic_global_783m.tif",
                         "USGS Astrogeology: Cassini ISS / Voyager mosaic"),
    "Ariel": MapSource(JPL_TMAPS + "ura1vuu2.jpg", "Caltech/JPL/USGS: Voyager 2 mosaic (southern hemisphere)", "black"),
    "Umbriel": MapSource(JPL_TMAPS + "ura2vuu2.jpg", "Caltech/JPL/USGS: Voyager 2 mosaic (southern hemisphere)", "black"),
    "Titania": MapSource(JPL_TMAPS + "ura3vuu2.jpg", "Caltech/JPL/USGS: Voyager 2 mosaic (southern hemisphere)", "black"),
    "Oberon": MapSource(JPL_TMAPS + "ura4vuu2.jpg", "Caltech/JPL/USGS: Voyager 2 mosaic (southern hemisphere)", "black"),
    "Miranda": MapSource(JPL_TMAPS + "ura5vuu2.jpg", "Caltech/JPL/USGS: Voyager 2 mosaic (southern hemisphere)", "black"),
    "Triton": MapSource(USGS + "Triton_Voyager2_ClrMosaic_GlobalFill_600m.tif",
                        "USGS Astrogeology: Voyager 2 colour mosaic"),
    "Pluto": MapSource(USGS + "Pluto_NewHorizons_Global_Mosaic_300m_Jul2017_8bit.tif",
                       "USGS Astrogeology: New Horizons LORRI / MVIC mosaic"),
    "Charon": MapSource(USGS + "Charon_NewHorizons_Global_Mosaic_300m_Jul2017_8bit.tif",
                        "USGS Astrogeology: New Horizons LORRI / MVIC mosaic"),
    "Ceres": MapSource(USGS + "Ceres_Dawn_FC_DLR_global_20ppd_Oct2015.tif", "USGS Astrogeology / DLR: Dawn FC mosaic"),
    # Its north polar cap was in winter darkness when Dawn mapped it, so is dark in the map.
    "Vesta": MapSource(USGS + "Vesta_Dawn_FC_HAMO_Mosaic_Global_74ppd.tif", "USGS Astrogeology: Dawn FC HAMO mosaic"),
    "Phobos": MapSource(JPL_TMAPS + "mar1kuu2.jpg", "Caltech/JPL/USGS: Viking mosaic", "none"),
    "Deimos": MapSource(JPL_TMAPS + "mar2kuu2.jpg", "Caltech/JPL/USGS: Viking mosaic", "white"),
}

_GEO_PIXEL_SCALE, _GEO_TIEPOINT = 33550, 33922


def _srgb_to_linear(a: np.ndarray) -> np.ndarray:
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def _linear_to_srgb(a: np.ndarray) -> np.ndarray:
    a = np.clip(a, 0.0, 1.0)
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * a ** (1 / 2.4) - 0.055)


def _left_longitude(im) -> float:
    """Longitude (deg east) of the left edge of a GeoTIFF; -180 when it has no geo tags."""
    tags = getattr(im, "tag_v2", {})
    if _GEO_TIEPOINT not in tags or _GEO_PIXEL_SCALE not in tags:
        return -180.0
    x0 = float(tags[_GEO_TIEPOINT][3])
    span = float(tags[_GEO_PIXEL_SCALE][0]) * im.size[0]  # the equator's length, metres
    return 360.0 * x0 / span


def _area_weights(h: int) -> np.ndarray:
    lat = np.radians(90.0 - (np.arange(h) + 0.5) * 180.0 / h)
    return np.cos(lat)[:, None]


def load_mosaic(src: Path, source: MapSource) -> tuple[np.ndarray, np.ndarray]:
    """A mosaic at most MAP_WIDTH wide, longitude -180 at the left edge: linear bands (h, w, 1 or
    3), averaged over the imaged pixels only, and the imaged fraction of each pixel (h, w)."""
    from PIL import Image

    Image.MAX_IMAGE_PIXELS = None  # the mosaics run to a few hundred megapixels
    im = Image.open(src)
    left = _left_longitude(im)
    im = im.convert("RGB" if im.mode == "RGB" else "L")
    w = min(MAP_WIDTH, im.size[0])
    h = w // 2
    # Shrink by an integer factor first (cheap on huge images), then resample.
    factor = max(1, im.size[0] // (2 * w))
    if factor > 1:
        im = im.reduce(factor)
    full = np.asarray(im, dtype=np.float32) / 255.0
    if full.ndim == 2:
        full = full[:, :, None]
    if source.nodata == "zero":
        valid = (full > 0).any(axis=2)
    elif source.nodata == "black":
        valid = full.max(axis=2) > 8 / 255
    elif source.nodata == "white":
        valid = full.min(axis=2) < 232 / 255
    else:
        valid = np.ones(full.shape[:2], bool)
    if source.nodata in ("black", "white"):  # JPEG ringing along the fill's edge: trim a few pixels
        from PIL import ImageFilter

        mask = Image.fromarray(valid.astype(np.uint8) * 255).filter(ImageFilter.MinFilter(7))
        valid = np.asarray(mask) > 127
    lin = _srgb_to_linear(full) * valid[:, :, None]

    def shrink(a: np.ndarray) -> np.ndarray:
        img = Image.fromarray(a.astype(np.float32), mode="F")
        return np.asarray(img.resize((w, h), Image.BOX), dtype=np.float64)

    weight = shrink(valid.astype(np.float32))
    bands = np.stack([shrink(lin[:, :, c]) for c in range(lin.shape[2])], axis=2)
    seen = weight > 1e-3
    bands[seen] /= weight[seen][:, None]
    # Longitude -180 at the left edge.
    shift = int(round((left + 180.0) / 360.0 * w)) % w
    return np.roll(bands, shift, axis=1), np.roll(weight, shift, axis=1)


def to_engine_map(src: Path, out: Path, source: MapSource, mean_srgb: tuple[int, int, int]) -> None:
    """Converts one mosaic (see the module notes) and writes it as a JPEG."""
    bands, weight = load_mosaic(src, source)
    h = bands.shape[0]
    area = _area_weights(h) * weight
    mean = (bands * area[:, :, None]).sum(axis=(0, 1)) / area.sum()
    # Unimaged areas take the mean; partly imaged pixels blend toward it.
    bands = bands * weight[:, :, None] + mean * (1.0 - weight[:, :, None])

    # Calibrate to the photometric mean colour.
    if source.balance or bands.shape[2] == 1:
        target = _srgb_to_linear(np.asarray(mean_srgb, dtype=np.float64) / 255.0)
        bands = bands * (target / np.maximum(mean, 1e-6))
    save_map(bands, out)


def save_map(linear: np.ndarray, out: Path) -> None:
    from PIL import Image

    rgb = (_linear_to_srgb(np.broadcast_to(linear, linear.shape[:2] + (3,))) * 255.0 + 0.5).astype(np.uint8)
    Image.fromarray(rgb, mode="RGB").save(out, quality=90, optimize=True)


def mosaic_path(name: str, raw: Path, refetch: bool) -> Path:
    """The cached source mosaic of a body (downloaded the first time)."""
    source = MOON_MAPS[name]
    return cached(raw / source.url.rsplit("/", 1)[1], lambda: get(source.url, timeout=1800), refetch)


def build_map(name: str, raw: Path, out_dir: Path, mean_srgb: tuple[int, int, int], refetch: bool) -> str:
    """Downloads (cached) and converts the map of one body into out_dir; returns its file name."""
    source = MOON_MAPS[name]
    src = mosaic_path(name, raw, refetch)
    file = f"{name.lower()}_map.jpg"
    print(f"  map of {name} ...", flush=True)
    to_engine_map(src, out_dir / file, source, mean_srgb)
    return file
