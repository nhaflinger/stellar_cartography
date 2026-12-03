"""Export a canonical star table to an engine build directory.

Build directory contents (spec: docs/data-format.md):
  stars.parquet   canonical table, all rows (source of truth for tooling)
  stars.scst      engine binary: fixed 20-byte records, brightest absolute magnitude first
  stars.phys      engine binary: Teff, radius, luminosity per record
  stars.info.tsv  catalogue ids, spectral type, magnitudes for every record (detail panel)
  labels.json     names for labelled stars, keyed by record index in stars.scst
  manifest.json   provenance, counts, bounds
"""

import json
import struct
from datetime import datetime, timezone
from pathlib import Path

import numpy as np
import pandas as pd

from . import __version__
from .color import linear_to_srgb8, teff_to_linear_rgb
from .physics import luminosity_lsun, radius_rsun
from .schema import StarFlags

SCST_MAGIC = b"SCST"
SCST_VERSION = 1
SCST_HEADER = struct.Struct("<4sHHQII8x")  # magic, version, header size, count, record size, frame
FRAME_GALACTIC_HELIOCENTRIC_PC = 1

RECORD_DTYPE = np.dtype(
    [
        ("x", "<f4"), ("y", "<f4"), ("z", "<f4"),   # heliocentric Galactic, parsecs
        ("abs_mag", "<f4"),
        ("r", "u1"), ("g", "u1"), ("b", "u1"),       # sRGB-encoded hue, max channel = 255
        ("flags", "u1"),                             # low 8 bits of StarFlags
    ]
)
assert SCST_HEADER.size == 32 and RECORD_DTYPE.itemsize == 20


# stars.phys: per-record physical parameters, same order as stars.scst (CPU-side data).
SCPH_MAGIC = b"SCPH"
SCPH_VERSION = 1
SCPH_HEADER = struct.Struct("<4sHHQI12x")  # magic, version, header size, count, record size
PHYS_DTYPE = np.dtype([("teff_k", "<f4"), ("radius_rsun", "<f4"), ("lum_lsun", "<f4"), ("reserved", "<f4")])
assert SCPH_HEADER.size == 32 and PHYS_DTYPE.itemsize == 16


def write_phys(path: Path, phys: np.ndarray) -> None:
    with open(path, "wb") as f:
        f.write(SCPH_HEADER.pack(SCPH_MAGIC, SCPH_VERSION, SCPH_HEADER.size, len(phys), PHYS_DTYPE.itemsize))
        f.write(phys.tobytes())


def read_phys(path: Path) -> np.ndarray:
    with open(path, "rb") as f:
        magic, version, hsize, count, rsize = SCPH_HEADER.unpack(f.read(SCPH_HEADER.size))
        if magic != SCPH_MAGIC or version != SCPH_VERSION or rsize != PHYS_DTYPE.itemsize:
            raise ValueError(f"{path}: not an SCPH v{SCPH_VERSION} file")
        f.seek(hsize)
        return np.fromfile(f, dtype=PHYS_DTYPE, count=count)


def write_scst(path: Path, records: np.ndarray) -> None:
    with open(path, "wb") as f:
        f.write(SCST_HEADER.pack(SCST_MAGIC, SCST_VERSION, SCST_HEADER.size, len(records),
                                 RECORD_DTYPE.itemsize, FRAME_GALACTIC_HELIOCENTRIC_PC))
        f.write(records.tobytes())


def read_scst(path: Path) -> np.ndarray:
    with open(path, "rb") as f:
        magic, version, hsize, count, rsize, _frame = SCST_HEADER.unpack(f.read(SCST_HEADER.size))
        if magic != SCST_MAGIC or version != SCST_VERSION or rsize != RECORD_DTYPE.itemsize:
            raise ValueError(f"{path}: not an SCST v{SCST_VERSION} file")
        f.seek(hsize)
        return np.fromfile(f, dtype=RECORD_DTYPE, count=count)


LABEL_TSV_COLUMNS = ["index", "name", "designation", "constellation", "spectral_type", "dist_pc", "app_mag"]


def write_labels_tsv(path: Path, labels: list[dict]) -> None:
    """Same content as labels.json, as UTF-8 TSV (simple to parse in C++). Empty field = null."""
    def cell(v) -> str:
        return "" if v is None else str(v).replace("\t", " ").replace("\n", " ")

    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\t".join(LABEL_TSV_COLUMNS) + "\n")
        for e in labels:
            f.write("\t".join(cell(e[c]) for c in LABEL_TSV_COLUMNS) + "\n")


INFO_TSV_COLUMNS = ["index", "hip", "hd", "name", "designation", "constellation", "spectral_type",
                    "app_mag", "ra_deg", "dec_deg"]


def write_info_tsv(path: Path, t: pd.DataFrame) -> None:
    """Per-star metadata for every exported record, in record order (row i = record i)."""
    def text(col: str) -> pd.Series:
        return t[col].astype("string").fillna("").str.replace(r"[\t\n]", " ", regex=True)

    def num(col: str, fmt: str) -> pd.Series:
        v = t[col]
        return pd.Series([("" if pd.isna(x) else fmt.format(x)) for x in v], index=t.index)

    out = pd.DataFrame({
        "index": np.arange(len(t)),
        "hip": num("hip", "{:d}"),
        "hd": num("hd", "{:d}"),
        "name": text("proper_name"),
        "designation": text("designation"),
        "constellation": text("constellation"),
        "spectral_type": text("spectral_type"),
        "app_mag": num("app_mag", "{:.2f}"),
        "ra_deg": num("ra_deg", "{:.5f}"),
        "dec_deg": num("dec_deg", "{:.5f}"),
    })
    out.to_csv(path, sep="\t", index=False, lineterminator="\n", encoding="utf-8")


def select_records(table: pd.DataFrame, max_dist_pc: float | None = None) -> pd.DataFrame:
    """The rows exported as engine records, in record order (row i = record i in stars.scst).

    Shared with the enrichment stage, which must key its outputs by the same record index.
    """
    flags = table["flags"].to_numpy()
    keep = (flags & int(StarFlags.NO_DISTANCE)) == 0
    keep &= table["abs_mag"].notna().to_numpy()
    if max_dist_pc is not None:
        keep &= (table["dist_pc"] <= max_dist_pc).to_numpy()
    return table[keep].sort_values("abs_mag", kind="stable").reset_index(drop=True)


def export(table: pd.DataFrame, out_dir: Path, *, sources: list[str], attribution: list[str],
           max_dist_pc: float | None = None) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    table.to_parquet(out_dir / "stars.parquet", index=False)

    flags = table["flags"].to_numpy()
    t = select_records(table, max_dist_pc)

    rgb8 = linear_to_srgb8(teff_to_linear_rgb(t["teff_k"].to_numpy()))
    rec = np.zeros(len(t), dtype=RECORD_DTYPE)
    rec["x"], rec["y"], rec["z"] = t["x_pc"], t["y_pc"], t["z_pc"]
    rec["abs_mag"] = t["abs_mag"]
    rec["r"], rec["g"], rec["b"] = rgb8[:, 0], rgb8[:, 1], rgb8[:, 2]
    rec["flags"] = t["flags"].to_numpy() & 0xFF
    write_scst(out_dir / "stars.scst", rec)

    phys = np.zeros(len(t), dtype=PHYS_DTYPE)
    teff = t["teff_k"].to_numpy(dtype=np.float64)
    lum = luminosity_lsun(t["abs_mag"].to_numpy(dtype=np.float64), teff)  # V-band BC; Gaia G needs its own
    # Floor at white-dwarf size: B-V photometry gives unphysical radii for some faint stars.
    phys["teff_k"], phys["lum_lsun"] = teff, lum
    phys["radius_rsun"] = np.clip(radius_rsun(lum, teff), 0.008, None)
    write_phys(out_dir / "stars.phys", phys)

    write_info_tsv(out_dir / "stars.info.tsv", t)

    labelled = t.index[((t["flags"] & int(StarFlags.NAMED)) != 0) | t["proper_name"].notna()]
    labels = []
    for i in labelled:
        row = t.loc[i]
        labels.append({
            "index": int(i),
            "name": None if pd.isna(row.proper_name) else row.proper_name,
            "designation": None if pd.isna(row.designation) else row.designation,
            "hip": None if pd.isna(row.hip) else int(row.hip),
            "constellation": None if pd.isna(row.constellation) else row.constellation,
            "spectral_type": None if pd.isna(row.spectral_type) else row.spectral_type,
            "dist_pc": round(float(row.dist_pc), 4),
            "app_mag": round(float(row.app_mag), 2),
        })
    (out_dir / "labels.json").write_text(json.dumps(labels, ensure_ascii=False, indent=0))
    write_labels_tsv(out_dir / "labels.tsv", labels)

    xyz = np.stack([rec["x"], rec["y"], rec["z"]], axis=1)
    manifest = {
        "format": {"stars": f"SCST v{SCST_VERSION}", "record_bytes": RECORD_DTYPE.itemsize,
                   "frame": "heliocentric Galactic Cartesian, parsecs (+X Galactic centre, +Z NGP)",
                   "order": "ascending absolute magnitude (most luminous first)"},
        "generated_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "pipeline_version": __version__,
        "sources": sources,
        "attribution": attribution,
        "counts": {
            "input_rows": int(len(table)),
            "exported_stars": int(len(rec)),
            "dropped_no_distance": int(((flags & int(StarFlags.NO_DISTANCE)) != 0).sum()),
            "labels": len(labels),
            "proper_names": int(t["proper_name"].notna().sum()),
        },
        "filters": {"max_dist_pc": max_dist_pc},
        "bounds_pc": {"min": xyz.min(axis=0).round(3).tolist(), "max": xyz.max(axis=0).round(3).tolist(),
                      "max_dist": float(np.linalg.norm(xyz, axis=1).max().round(3))},
        "abs_mag_range": [float(rec["abs_mag"].min()), float(rec["abs_mag"].max())],
    }
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2))
    return manifest
