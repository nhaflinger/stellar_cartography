"""SIMBAD: the authoritative name, object type, spectral type, radial velocity and identifiers
of each record, plus the cross-identifiers other sources are matched by (Gaia DR3, TIC, WDS).

Records are matched by catalogue number (HIP, GJ, HD, HR), never by position, so that fast-moving
nearby stars match as reliably as any other. The identifiers are uploaded to SIMBAD's TAP service
in chunks and joined against its ident table server-side.
"""

import io
import re
from xml.sax.saxutils import escape

import numpy as np
import pandas as pd

from . import net
from .records import identifiers

NAME = "simbad"
ATTRIBUTION = ("SIMBAD database, operated at CDS, Strasbourg, France "
               "(Wenger et al. 2000, A&AS 143, 9)")

CHUNK = 20000

_QUERY = """
SELECT t.rec, t.prio, b.oid, b.main_id, b.otype, b.sp_type, b.rvz_radvel, b.nbref,
       b.ra, b.dec, b.pmra, b.pmdec, b.plx_value, s.ids
FROM TAP_UPLOAD.t AS t
JOIN ident AS i ON i.id = t.ident
JOIN basic AS b ON b.oid = i.oidref
JOIN ids AS s ON s.oidref = b.oid
"""

# Latest Teff / log g / [Fe/H] determination per object (mesFe_h holds every published one).
_FEH_QUERY = """
SELECT t.oid, m.teff, m.log_g, m.fe_h, m.bibcode
FROM TAP_UPLOAD.t AS t JOIN mesFe_h AS m ON m.oidref = t.oid
"""

# Identifiers worth showing as "also known as", in this order. Everything else (survey
# catalogue numbers by the dozen) is left out.
ALIAS_PREFIXES = ["NAME ", "* ", "V* ", "GJ ", "HD ", "HR ", "HIP ", "BD", "CD", "CPD", "LHS ", "LTT ",
                  "Ross ", "Wolf ", "LP ", "G ", "WDS J", "Gaia DR3 ", "TIC ", "2MASS J"]
MAX_ALIASES = 16


def _votable(df: pd.DataFrame, fields: list[tuple[str, str]]) -> bytes:
    head = "".join(
        f'<FIELD name="{n}" datatype="{t}"' + (' arraysize="*"' if t == "char" else "") + "/>"
        for n, t in fields)
    rows = "".join("<TR>" + "".join(f"<TD>{escape(str(v))}</TD>" for v in r) + "</TR>"
                   for r in df.itertuples(index=False))
    return (f'<?xml version="1.0"?><VOTABLE version="1.3" xmlns="http://www.ivoa.net/xml/VOTable/v1.3">'
            f"<RESOURCE><TABLE>{head}<DATA><TABLEDATA>{rows}</TABLEDATA></DATA></TABLE></RESOURCE></VOTABLE>"
            ).encode("utf-8")


def _tap_upload(query: str, table: bytes) -> pd.DataFrame:
    def run(url: str) -> bytes:
        return net.post_multipart(url, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv",
                                        "MAXREC": "2000000", "UPLOAD": "t,param:t", "QUERY": query},
                                  {"t": ("t.xml", table, "application/x-votable+xml")})
    return pd.read_csv(io.BytesIO(net.first_working(net.SIMBAD_TAP, run)), keep_default_na=False,
                       na_values=[""])


def fetch(records: pd.DataFrame, refetch: bool = False) -> pd.DataFrame:
    """Raw SIMBAD rows (one per resolved identifier), cached in data/raw/simbad/."""
    ids = identifiers(records)
    path = net.raw_dir(NAME) / f"basic_{records['source'].iloc[0]}_{len(records)}.csv"

    def download() -> bytes:
        parts = []
        for s in range(0, len(ids), CHUNK):
            chunk = ids.iloc[s:s + CHUNK][["index", "prio", "ident"]]
            print(f"  SIMBAD identifiers {s:,}-{s + len(chunk):,} of {len(ids):,}", flush=True)
            parts.append(_tap_upload(_QUERY, _votable(chunk, [("rec", "int"), ("prio", "int"),
                                                              ("ident", "char")])))
        return pd.concat(parts).to_csv(index=False).encode()

    net.cached(path, download, refetch)
    return pd.read_csv(path, keep_default_na=False, na_values=[""])


def fetch_fe_h(oids: np.ndarray, tag: str, refetch: bool = False) -> pd.DataFrame:
    path = net.raw_dir(NAME) / f"fe_h_{tag}.csv"

    def download() -> bytes:
        parts = []
        u = pd.DataFrame({"oid": np.unique(oids)})
        for s in range(0, len(u), CHUNK):
            print(f"  SIMBAD Teff/logg/[Fe/H] {s:,} of {len(u):,}", flush=True)
            parts.append(_tap_upload(_FEH_QUERY, _votable(u.iloc[s:s + CHUNK], [("oid", "long")])))
        return pd.concat(parts).to_csv(index=False).encode()

    net.cached(path, download, refetch)
    return pd.read_csv(path, keep_default_na=False, na_values=[""])


def fetch_otypes(refetch: bool = False) -> dict[str, str]:
    path = net.raw_dir(NAME) / "otypedef.csv"
    q = "SELECT otype, description FROM otypedef"
    net.cached(path, lambda: net.first_working(
        net.SIMBAD_TAP, lambda u: net.get(u, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv", "QUERY": q})),
        refetch)
    d = pd.read_csv(path, keep_default_na=False)
    return dict(zip(d["otype"], d["description"]))


def _norm(ident: str) -> str:
    return re.sub(r"\s+", " ", ident.strip())


def parse_ids(ids: str) -> dict:
    """Pull the cross-match keys and a short alias list out of SIMBAD's '|'-separated ids."""
    out = {"gaia_dr3": None, "tic": [], "wds": None, "wds_comp": None, "names": [], "aliases": []}
    if not isinstance(ids, str):
        return out
    all_ids = [_norm(x) for x in ids.split("|") if x.strip()]
    for x in all_ids:
        if x.startswith("Gaia DR3 "):
            out["gaia_dr3"] = x[9:]
        elif x.startswith("TIC "):
            out["tic"].append(x[4:])
        elif x.startswith("WDS J") and out["wds"] is None:
            m = re.match(r"WDS J(\d{5}[+-]\d{4})(.*)$", x)
            if m:
                out["wds"], out["wds_comp"] = m.group(1), m.group(2).strip() or None
        elif x.startswith("NAME "):
            out["names"].append(x[5:])
    for p in ALIAS_PREFIXES:
        for x in all_ids:
            if x.startswith(p) and x not in out["aliases"] and len(out["aliases"]) < MAX_ALIASES:
                if p == "G " and not re.match(r"G \d+-\d+", x):  # 'G 140-24' (Giclas), not other G...
                    continue
                out["aliases"].append(x)
    return out


def build(records: pd.DataFrame, refetch: bool = False) -> pd.DataFrame:
    """One row per matched record: the stars.simbad.tsv table (see docs/data-format.md)."""
    raw = fetch(records, refetch)
    if raw.empty:
        return pd.DataFrame()
    # Best identifier per record (lowest prio; HIP first), then one row per record.
    raw = raw.sort_values(["rec", "prio"], kind="stable").drop_duplicates("rec")
    otypes = fetch_otypes(refetch)

    tag = f"{records['source'].iloc[0]}_{len(records)}"
    feh = fetch_fe_h(raw["oid"].to_numpy(), tag, refetch)
    if not feh.empty:
        feh["year"] = pd.to_numeric(feh["bibcode"].fillna("").astype(str).str[:4], errors="coerce").fillna(0)
        feh = feh.sort_values(["oid", "year"]).drop_duplicates("oid", keep="last").set_index("oid")

    parsed = raw["ids"].apply(parse_ids)
    rec = records.set_index("index")
    out = pd.DataFrame({
        "index": raw["rec"].astype(int).to_numpy(),
        "simbad_id": raw["main_id"].map(_norm).to_numpy(),
        "otype": raw["otype"].to_numpy(),
        "otype_label": raw["otype"].map(lambda o: otypes.get(o, "")).to_numpy(),
        "sp_type": raw["sp_type"].to_numpy(),
        "rv_kms": raw["rvz_radvel"].round(2).to_numpy(),
        "nbref": raw["nbref"].to_numpy(),
        "ra_deg": raw["ra"].round(7).to_numpy(),
        "dec_deg": raw["dec"].round(7).to_numpy(),
        "pmra_masyr": raw["pmra"].round(3).to_numpy(),
        "pmdec_masyr": raw["pmdec"].round(3).to_numpy(),
        "plx_mas": raw["plx_value"].round(4).to_numpy(),
        "teff_k": raw["oid"].map(feh["teff"]).to_numpy() if not feh.empty else np.nan,
        "logg": raw["oid"].map(feh["log_g"]).round(2).to_numpy() if not feh.empty else np.nan,
        "fe_h": raw["oid"].map(feh["fe_h"]).round(2).to_numpy() if not feh.empty else np.nan,
        "fe_h_ref": raw["oid"].map(feh["bibcode"]).to_numpy() if not feh.empty else None,
        "gaia_dr3": [p["gaia_dr3"] for p in parsed],
        "tic": [",".join(p["tic"]) or None for p in parsed],
        "wds": [p["wds"] for p in parsed],
        "wds_comp": [p["wds_comp"] for p in parsed],
        "names": ["|".join(p["names"]) or None for p in parsed],
        "aliases": ["|".join(p["aliases"]) or None for p in parsed],
    })
    out = out.sort_values("index").reset_index(drop=True)
    out["dist_pc"] = rec["dist_pc"].reindex(out["index"]).to_numpy()
    return out
