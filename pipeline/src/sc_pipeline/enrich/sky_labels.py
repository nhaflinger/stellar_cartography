"""Names for features of the sky that are not stars: the Magellanic Clouds and other galaxies, the
large emission nebulae, supernova remnants and dark clouds that show in the sky dome.

A curated list (FEATURES): each feature's position comes from SIMBAD (its basic table, by the
identifier given), its size is the published apparent extent (major axis, degrees). The engine
places a name at its direction on the dome and shows it when the feature is large enough on
screen to be seen, galaxies always. The nebulae with image cards (nebulae.py) are named there.

Writes sky_labels.tsv (spec in docs/data-format.md). SIMBAD's answer is cached in
data/raw/sky_labels/.
"""

from dataclasses import dataclass
from pathlib import Path

import pandas as pd

from . import net

ATTRIBUTION = "Sky feature positions: SIMBAD, CDS, Strasbourg (Wenger et al. 2000)."


@dataclass(frozen=True)
class Feature:
    name: str
    simbad: str        # identifier to look up (SIMBAD's ident table, exact spelling)
    kind: str          # galaxy, nebula (emission), remnant (supernova), dark (dust cloud)
    size_deg: float    # apparent extent, major axis
    always: bool = False  # named at any size (the galaxies)


FEATURES = [
    Feature("Large Magellanic Cloud", "NAME LMC", "galaxy", 10.75, True),
    Feature("Small Magellanic Cloud", "NAME SMC", "galaxy", 5.3, True),
    Feature("Andromeda Galaxy", "M  31", "galaxy", 3.2, True),
    Feature("Triangulum Galaxy", "M  33", "galaxy", 1.2, True),
    Feature("Tarantula Nebula", "NAME Tarantula Nebula", "nebula", 0.67),
    Feature("Carina Nebula", "NAME Carina Nebula", "nebula", 2.0),
    Feature("Rosette Nebula", "NAME Rosette Nebula", "nebula", 1.3),
    Feature("North America Nebula", "NAME North America Nebula", "nebula", 2.0),
    Feature("Pelican Nebula", "NAME Pelican Nebula", "nebula", 1.0),
    Feature("Heart Nebula", "NAME Heart Nebula", "nebula", 2.5),
    Feature("Soul Nebula", "IC 1848", "nebula", 2.5),
    Feature("California Nebula", "NAME California Nebula", "nebula", 2.7),
    Feature("Eagle Nebula", "M  16", "nebula", 0.6),
    Feature("Omega Nebula", "M  17", "nebula", 0.8),
    Feature("Trifid Nebula", "M  20", "nebula", 0.5),
    Feature("Gamma Cygni Nebula", "IC 1318", "nebula", 4.0),
    Feature("Flame Nebula", "NAME Flame Nebula", "nebula", 0.5),
    Feature("Horsehead Nebula", "NAME Horsehead Nebula", "dark", 0.13),
    Feature("Barnard's Loop", "NAME Barnard's Loop", "nebula", 10.0),
    Feature("Lambda Orionis Ring", "SH  2-264", "nebula", 5.0),
    Feature("Gum Nebula", "NAME GUM Nebula", "nebula", 36.0),
    Feature("Cygnus Loop", "NAME Cygnus Loop", "remnant", 3.0),
    Feature("Vela Supernova Remnant", "NAME Vela SNR", "remnant", 8.0),
    Feature("Coalsack", "NAME Coalsack Nebula", "dark", 7.0),
    Feature("Pipe Nebula", "NAME Pipe Nebula", "dark", 7.0),
    Feature("Rho Ophiuchi Clouds", "NAME rho Oph Dark Cloud", "dark", 4.0),
]


def fetch(refetch: bool) -> pd.DataFrame:
    ids = sorted({f.simbad for f in FEATURES})
    quoted = ",".join("'" + i.replace("'", "''") + "'" for i in ids)
    q = ("SELECT i.id AS ident, b.main_id, b.otype, b.ra, b.dec FROM ident AS i "
         f"JOIN basic AS b ON b.oid = i.oidref WHERE i.id IN ({quoted})")
    path = net.raw_dir("sky_labels") / "simbad.csv"
    net.cached(path, lambda: net.first_working(
        net.SIMBAD_TAP, lambda u: net.get(u, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv", "QUERY": q})),
        refetch)
    return pd.read_csv(path, keep_default_na=False, na_values=[""]).drop_duplicates("ident").set_index("ident")


def build(build_dir: Path, refetch: bool) -> tuple[pd.DataFrame, dict]:
    sim = fetch(refetch)
    rows, missing = [], []
    for f in FEATURES:
        if f.simbad not in sim.index or pd.isna(sim.at[f.simbad, "ra"]):
            missing.append(f.name)
            continue
        s = sim.loc[f.simbad]
        rows.append({"name": f.name, "kind": f.kind, "ra_deg": round(float(s["ra"]), 5),
                     "dec_deg": round(float(s["dec"]), 5), "size_deg": f.size_deg, "always": int(f.always),
                     "simbad_id": s["main_id"]})
    out = pd.DataFrame(rows, columns=["name", "kind", "ra_deg", "dec_deg", "size_deg", "always", "simbad_id"])
    stats = {"features": len(out), "missing_in_simbad": missing}
    print(f"  {len(out)} sky features named" + (f"; not found in SIMBAD: {', '.join(missing)}" if missing else ""))
    return out, stats
