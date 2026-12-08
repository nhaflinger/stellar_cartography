"""Enrichment: per-star metadata from other archives, added to an existing build.

    sc-pipeline enrich [BUILD_DIR] [--refetch] [--only simbad,planets,doubles] [--no-eu]

Writes, next to stars.scst (row keys are record indices in stars.scst; spec in docs/data-format.md):
  stars.simbad.tsv   SIMBAD name, object type, spectral type, RV, Teff/logg/[Fe/H], identifiers
  planets.tsv        known exoplanets and candidates (NASA Exoplanet Archive, TESS, exoplanet.eu);
                     exoplanet_styles.tsv and textures/exo_*.jpg, the illustrative look of each kind
  doubles.tsv        WDS pairs of each star's system, with ORB6 orbits where published
  solar_system.tsv   the Sun's planets, dwarf planets, notable small bodies and moons: orbital
                     elements, physical data, orientation; image maps in textures/, shape
                     models in shapes/
  nebulae.tsv        the sky's named nebulae and nearby galaxies as image cards (stars removed), with
                     textures/neb_*.png; dark clouds as names, places and descriptions
  black_holes.tsv    black holes: Gaia DR4's dormant ones with their companions' orbits, X-ray
                     binaries with measured masses (BlackCAT, Cygnus X-1) and Sagittarius A*
  gaia_stars.scst    Gaia DR3's stars to G = 12 that the catalogue lacks, as points (stars.scst's
                     record format)
  sky_dome.scsk      the sky dome: Gaia DR3's stars fainter than every star drawn as a point,
                     summed into a Galactic map of surface brightness and colour (the Milky Way's glow)
and records what was done under "enrichment" in manifest.json.

SIMBAD runs first: the other stages match through its cross-identifiers (Gaia DR3, TIC, WDS).
Downloads are cached in data/raw/{simbad,planets,wds,solar,black_holes,nebulae,gaia_stars,gaia_sky,halpha}/; --refetch downloads again.
"""

import json
from datetime import datetime, timezone
from pathlib import Path

import numpy as np
import pandas as pd

from . import black_holes, doubles, exo_maps, gaia_stars, nebulae, net, planets, simbad, sky, solar
from .net import ServiceError
from .records import load_records

STAGES = ("simbad", "planets", "doubles", "solar", "blackholes", "gaia", "nebulae", "sky")


def write_tsv(df: pd.DataFrame, path: Path) -> None:
    """UTF-8 TSV, header row, empty field = null, no tabs/newlines inside fields, integers
    written without a decimal point."""
    out = df.copy()
    for c in out.columns:
        s = out[c]
        if pd.api.types.is_float_dtype(s) and s.dropna().apply(float.is_integer).all() and c in INTEGER_COLUMNS:
            out[c] = s.astype("Int64")
        elif s.dtype == object or pd.api.types.is_string_dtype(s):
            out[c] = s.astype("string").str.replace(r"[\t\r\n]+", " ", regex=True)
    out.to_csv(path, sep="\t", index=False, lineterminator="\n", encoding="utf-8", na_rep="")


INTEGER_COLUMNS = {"index", "nbref", "disc_year", "sys_stars", "sys_planets", "circumbinary", "first_obs",
                   "last_obs", "nobs", "orbit_grade", "optical", "teff_k", "host_teff_k", "eq_temp_k",
                   "synchronous", "color_r", "color_g", "color_b", "galaxy"}


def run(build_dir: Path, *, refetch: bool = False, only: list[str] | None = None, include_eu: bool = True) -> dict:
    stages = only or list(STAGES)
    records = load_records(build_dir)
    print(f"{build_dir}: {len(records):,} records")
    report: dict = {}

    sim = pd.DataFrame()
    sim_path = build_dir / "stars.simbad.tsv"
    if "simbad" in stages:
        print("SIMBAD")
        sim = simbad.build(records, refetch)
        write_tsv(sim, sim_path)
        report["simbad"] = {"matched_records": int(len(sim)),
                            "with_fe_h": int(sim["fe_h"].notna().sum()) if len(sim) else 0,
                            "with_gaia_dr3": int(sim["gaia_dr3"].notna().sum()) if len(sim) else 0,
                            "in_wds": int(sim["wds"].notna().sum()) if len(sim) else 0}
    elif sim_path.exists():
        sim = pd.read_csv(sim_path, sep="\t", dtype={"gaia_dr3": "string", "tic": "string", "wds": "string"},
                          keep_default_na=False, na_values=[""])

    if "planets" in stages:
        print("Exoplanets")
        pl, stats = planets.build(records, sim, refetch, include_eu)
        write_tsv(pl, build_dir / "planets.tsv")
        stats["styles"] = exo_maps.build(build_dir, net.raw_dir("solar"), pl["planet_class"], refetch)
        report["planets"] = stats

    if "doubles" in stages:
        print("Double stars")
        if sim.empty:
            print("  skipped: needs stars.simbad.tsv (run the simbad stage)")
        else:
            d = doubles.build(sim, refetch)
            write_tsv(d, build_dir / "doubles.tsv")
            report["doubles"] = {"pairs": int(len(d)), "records": int(d["index"].nunique()) if len(d) else 0,
                                 "with_orbit": int(d["period_yr"].notna().sum()) if len(d) else 0}

    if "solar" in stages:
        print("Solar System")
        ss, stats = solar.build(build_dir, refetch)
        write_tsv(ss, build_dir / "solar_system.tsv")
        report["solar"] = stats

    if "blackholes" in stages:
        print("Black holes")
        bh, stats = black_holes.build(build_dir, refetch)
        write_tsv(bh, build_dir / "black_holes.tsv")
        report["blackholes"] = stats

    if "gaia" in stages:
        print("Gaia stars (points)")
        if sim.empty:
            print("  skipped: needs stars.simbad.tsv (run the simbad stage)")
        else:
            report["gaia"] = gaia_stars.build(build_dir, sim, refetch)

    if "nebulae" in stages:  # after the Gaia stars: a galaxy card leaves out the stars drawn as points
        print("Nebulae")
        neb, stats = nebulae.build(build_dir, refetch)
        write_tsv(neb, build_dir / "nebulae.tsv")
        report["nebulae"] = stats

    if "sky" in stages:  # after the nebulae: their patches of the hydrogen glow are left to them
        print("Sky dome (Gaia DR3)")
        # The dome holds the light of the stars fainter than every star drawn as a point.
        cut = gaia_stars.MAG_LIMIT if (build_dir / "gaia_stars.scst").exists() else 9.0
        report["sky"] = sky.build(build_dir, refetch, mag_min=cut)

    manifest_path = build_dir / "manifest.json"
    manifest = json.loads(manifest_path.read_text())
    enr = manifest.get("enrichment", {})
    enr.update({k: v for k, v in report.items()})
    enr["generated_utc"] = datetime.now(timezone.utc).isoformat(timespec="seconds")
    enr["attribution"] = [simbad.ATTRIBUTION, *planets.ATTRIBUTION, doubles.ATTRIBUTION, *solar.ATTRIBUTION, black_holes.ATTRIBUTION, nebulae.ATTRIBUTION, gaia_stars.ATTRIBUTION, sky.ATTRIBUTION]
    manifest["enrichment"] = enr
    manifest_path.write_text(json.dumps(manifest, indent=2, default=_json_default))
    return report


def _json_default(o):
    if isinstance(o, (np.integer,)):
        return int(o)
    if isinstance(o, (np.floating,)):
        return float(o)
    raise TypeError(type(o))


__all__ = ["run", "STAGES", "ServiceError"]
