"""Exoplanets: every known planet and planet candidate, matched to its host star's record.

Three sources, merged without duplicates:
  NASA Exoplanet Archive, pscomppars   confirmed planets, one row each with a self-consistent
                                        best parameter set (status 'confirmed')
  NASA Exoplanet Archive, toi           TESS Objects of Interest still awaiting confirmation:
                                        dispositions PC / APC only (status 'candidate'); the
                                        confirmed ones are already in pscomppars, false
                                        positives are dropped
  exoplanet.eu                          planets the Encyclopaedia lists that NASA does not
                                        (it is more inclusive: brown-dwarf-mass companions,
                                        unconfirmed and controversial claims), with its own
                                        status in lower case

Host matching, first that succeeds: Gaia DR3 id, TIC id (both via SIMBAD's identifiers for each
record), HIP number, HD number, then position (allowing for proper motion between catalogue
epochs) with a distance check. Hosts with no record (common: TESS's faint M dwarfs are below
HYG's limit) are kept, with their own position, so the engine can still place the system.

Each planet is classed by size and temperature (super-Earth, mini-Neptune, hot Jupiter, lava
world, ...): see planet_classes.py.
"""

import io
import re

import numpy as np
import pandas as pd

from ..coords import icrs_to_galactic_xyz
from . import net
from .planet_classes import classify
from .records import match_positions

NAME = "planets"
ATTRIBUTION = [
    "NASA Exoplanet Archive, operated by the California Institute of Technology under contract with NASA "
    "(Exoplanet Exploration Program); Planetary Systems Composite Parameters and TESS Project Candidates tables",
    "The Extrasolar Planets Encyclopaedia, exoplanet.eu (Schneider et al. 2011, A&A 532, A79)",
]

M_JUP_EARTH = 317.828
R_JUP_EARTH = 11.209

NASA_COLUMNS = ("pl_name,hostname,hd_name,hip_name,tic_id,gaia_dr3_id,ra,dec,sy_dist,sy_pmra,sy_pmdec,"
                "sy_snum,sy_pnum,cb_flag,discoverymethod,disc_year,disc_facility,pl_orbper,pl_orbsmax,"
                "pl_orbeccen,pl_orbincl,pl_rade,pl_bmasse,pl_bmassprov,pl_eqt,pl_insol,pl_dens,"
                "st_spectype,st_teff,st_rad,st_mass,st_age,st_met,pl_controv_flag")
TOI_COLUMNS = ("toi,tid,tfopwg_disp,ra,dec,st_dist,st_pmra,st_pmdec,pl_orbper,pl_rade,pl_eqt,pl_insol,"
               "st_teff,st_rad,toi_created")

OUT_COLUMNS = ["index", "planet", "host", "kind", "status", "catalog", "discovery_method", "disc_year", "disc_facility",
               "period_d", "a_au", "ecc", "incl_deg", "radius_earth", "mass_earth", "mass_kind", "eq_temp_k",
               "insol_earth", "density_gcc", "radius_est_earth", "eq_temp_est_k", "size_class", "temp_class",
               "planet_class", "host_sp_type", "host_teff_k", "host_radius_rsun", "host_mass_msun",
               "host_age_gyr", "host_fe_h", "sys_stars", "sys_planets", "circumbinary", "host_ra_deg",
               "host_dec_deg", "host_dist_pc", "host_x_pc", "host_y_pc", "host_z_pc", "match"]


def _csv(data: bytes) -> pd.DataFrame:
    return pd.read_csv(io.BytesIO(data), low_memory=False)


def fetch_nasa(refetch: bool = False) -> pd.DataFrame:
    path = net.raw_dir(NAME) / "nasa_pscomppars.csv"
    net.cached(path, lambda: net.nasa_tap(f"select {NASA_COLUMNS} from pscomppars"), refetch)
    return pd.read_csv(path, low_memory=False)


def fetch_toi(refetch: bool = False) -> pd.DataFrame:
    path = net.raw_dir(NAME) / "nasa_toi.csv"
    net.cached(path, lambda: net.nasa_tap(f"select {TOI_COLUMNS} from toi where tfopwg_disp in ('PC','APC')"),
               refetch)
    return pd.read_csv(path, low_memory=False)


def fetch_eu(refetch: bool = False) -> pd.DataFrame:
    # The Encyclopaedia streams its export slowly (several minutes); be patient.
    path = net.raw_dir(NAME) / "exoplanet_eu.csv"
    net.cached(path, lambda: net.get(net.EXOPLANET_EU_CSV, timeout=3600), refetch)
    return pd.read_csv(path, low_memory=False)


def _norm_name(s) -> str:
    return re.sub(r"[^a-z0-9]", "", str(s).lower())


def _catalog_number(s, prefix: str) -> int | None:
    m = re.match(rf"^{prefix}\s*(\d+)", str(s).strip()) if isinstance(s, str) else None
    return int(m.group(1)) if m else None


class HostMatcher:
    """Maps host identifiers / positions to record indices."""

    def __init__(self, records: pd.DataFrame, simbad: pd.DataFrame):
        self.records = records
        self.by_gaia: dict[str, int] = {}
        self.by_tic: dict[str, int] = {}
        if not simbad.empty:
            for i, g, tics in zip(simbad["index"], simbad["gaia_dr3"], simbad["tic"]):
                if isinstance(g, str):
                    self.by_gaia.setdefault(g, int(i))
                if isinstance(tics, str):
                    for t in tics.split(","):
                        self.by_tic.setdefault(t, int(i))
        # Lowest record index first = most luminous, so a number shared by a pair goes to the primary.
        self.by_hip = {int(h): int(i) for i, h in zip(records["index"][::-1], records["hip"][::-1]) if pd.notna(h)}
        self.by_hd = {int(h): int(i) for i, h in zip(records["index"][::-1], records["hd"][::-1]) if pd.notna(h)}
        # Names: SIMBAD's names and readable aliases, and the catalogue's own name/designation.
        self.by_name: dict[str, int] = {}
        if not simbad.empty:
            for i, names, aliases in zip(simbad["index"], simbad["names"], simbad["aliases"]):
                for n in f"{names if isinstance(names, str) else ''}|{aliases if isinstance(aliases, str) else ''}".split("|"):
                    n = re.sub(r"^(NAME|V\*|\*\*|\*)\s+", "", n.strip())
                    if n:
                        self.by_name.setdefault(_norm_name(n), int(i))
        for i, a, b in zip(records["index"][::-1], records["proper_name"][::-1], records["designation"][::-1]):
            for n in (a, b):
                if isinstance(n, str):
                    self.by_name.setdefault(_norm_name(n), int(i))
        # Positions: SIMBAD's (epoch J2000) where known, else the catalogue's own.
        ra = records["ra_deg"].to_numpy(dtype=np.float64).copy()
        dec = records["dec_deg"].to_numpy(dtype=np.float64).copy()
        if not simbad.empty:
            ok = simbad["ra_deg"].notna() & simbad["dec_deg"].notna()
            ra[simbad.loc[ok, "index"].to_numpy()] = simbad.loc[ok, "ra_deg"].to_numpy()
            dec[simbad.loc[ok, "index"].to_numpy()] = simbad.loc[ok, "dec_deg"].to_numpy()
        self.ra, self.dec = ra, dec
        self.dist = records["dist_pc"].to_numpy(dtype=np.float64)

    def match(self, hosts: pd.DataFrame) -> tuple[np.ndarray, list[str]]:
        """hosts: columns gaia, tic, hip, hd, names ('|'-separated) (any may be missing / NaN), ra,
        dec, dist, pm (mas/yr)."""
        n = len(hosts)
        idx = np.full(n, -1, dtype=np.int64)
        how = ["none"] * n
        for k, r in enumerate(hosts.itertuples(index=False)):
            for kind, table, key in (("gaia", self.by_gaia, getattr(r, "gaia", None)),
                                     ("tic", self.by_tic, getattr(r, "tic", None)),
                                     ("hip", self.by_hip, getattr(r, "hip", None)),
                                     ("hd", self.by_hd, getattr(r, "hd", None))):
                if key is not None and not (isinstance(key, float) and np.isnan(key)) and key in table:
                    idx[k], how[k] = table[key], kind
                    break
            else:
                for n in str(getattr(r, "names", None) or "").split("|"):
                    if n.strip() and (j := self.by_name.get(_norm_name(n))) is not None:
                        idx[k], how[k] = j, "name"
                        break
        todo = np.nonzero(idx < 0)[0]
        if len(todo):
            h = hosts.iloc[todo]
            pm = np.nan_to_num(h["pm"].to_numpy(dtype=np.float64), nan=0.0)
            tol = 3.0 + np.abs(pm) * 30.0 / 1000.0  # 3" + up to 30 years of proper motion
            m = match_positions(self.ra, self.dec, self.dist, h["ra"], h["dec"], h["dist"], tol)
            for k, j in zip(todo, m):
                if j >= 0:
                    idx[k], how[k] = j, "position"
        return idx, how


def _host_xyz(df: pd.DataFrame) -> pd.DataFrame:
    xyz = icrs_to_galactic_xyz(df["host_ra_deg"], df["host_dec_deg"], df["host_dist_pc"])
    df["host_x_pc"], df["host_y_pc"], df["host_z_pc"] = (np.round(xyz[:, i], 4) for i in range(3))
    return df


def _nasa(nasa: pd.DataFrame, matcher: HostMatcher) -> pd.DataFrame:
    hosts = pd.DataFrame({
        "gaia": nasa["gaia_dr3_id"].astype("string").str.replace("Gaia DR3 ", "", regex=False),
        "tic": nasa["tic_id"].astype("string").str.replace("TIC ", "", regex=False),
        "hip": [_catalog_number(s, "HIP") for s in nasa["hip_name"]],
        "hd": [_catalog_number(s, "HD") for s in nasa["hd_name"]],
        "names": nasa["hostname"],
        "ra": nasa["ra"], "dec": nasa["dec"], "dist": nasa["sy_dist"],
        "pm": np.hypot(nasa["sy_pmra"], nasa["sy_pmdec"]),
    }).astype(object).where(lambda d: d.notna(), None)
    hosts[["ra", "dec", "dist", "pm"]] = hosts[["ra", "dec", "dist", "pm"]].astype(float)
    idx, how = matcher.match(hosts)
    return pd.DataFrame({
        "index": idx, "planet": nasa["pl_name"], "host": nasa["hostname"],
        "status": np.where(nasa["pl_controv_flag"] == 1, "controversial", "confirmed"),
        "catalog": "nasa", "discovery_method": nasa["discoverymethod"], "disc_year": nasa["disc_year"],
        "disc_facility": nasa["disc_facility"], "period_d": nasa["pl_orbper"], "a_au": nasa["pl_orbsmax"],
        "ecc": nasa["pl_orbeccen"], "incl_deg": nasa["pl_orbincl"], "radius_earth": nasa["pl_rade"],
        "mass_earth": nasa["pl_bmasse"],
        "mass_kind": nasa["pl_bmassprov"].map({"Mass": "mass", "Msini": "msini", "M-R relationship": "estimated",
                                               "Msin(i)/sin(i)": "mass"}).fillna(nasa["pl_bmassprov"]),
        "eq_temp_k": nasa["pl_eqt"], "insol_earth": nasa["pl_insol"], "density_gcc": nasa["pl_dens"],
        "host_sp_type": nasa["st_spectype"], "host_teff_k": nasa["st_teff"], "host_radius_rsun": nasa["st_rad"],
        "host_mass_msun": nasa["st_mass"], "host_age_gyr": nasa["st_age"], "host_fe_h": nasa["st_met"],
        "sys_stars": nasa["sy_snum"], "sys_planets": nasa["sy_pnum"], "circumbinary": nasa["cb_flag"],
        "host_ra_deg": nasa["ra"], "host_dec_deg": nasa["dec"], "host_dist_pc": nasa["sy_dist"], "match": how,
    })


def _toi(toi: pd.DataFrame, matcher: HostMatcher) -> pd.DataFrame:
    hosts = pd.DataFrame({
        "tic": toi["tid"].astype("Int64").astype("string"), "ra": toi["ra"], "dec": toi["dec"],
        "dist": toi["st_dist"], "pm": np.hypot(toi["st_pmra"], toi["st_pmdec"]),
    }).astype(object).where(lambda d: d.notna(), None)
    hosts[["ra", "dec", "dist", "pm"]] = hosts[["ra", "dec", "dist", "pm"]].astype(float)
    idx, how = matcher.match(hosts)
    n_per_host = toi.groupby("tid")["toi"].transform("count")
    return pd.DataFrame({
        "index": idx, "planet": "TOI-" + toi["toi"].map(lambda v: f"{v:.2f}"),
        "host": "TIC " + toi["tid"].astype("Int64").astype(str),
        "status": "candidate", "catalog": "toi", "discovery_method": "Transit", "disc_year":
            pd.to_datetime(toi["toi_created"], errors="coerce").dt.year, "disc_facility": "TESS",
        "period_d": toi["pl_orbper"], "radius_earth": toi["pl_rade"], "eq_temp_k": toi["pl_eqt"],
        "insol_earth": toi["pl_insol"], "host_teff_k": toi["st_teff"], "host_radius_rsun": toi["st_rad"],
        "sys_planets": n_per_host, "host_ra_deg": toi["ra"], "host_dec_deg": toi["dec"],
        "host_dist_pc": toi["st_dist"], "match": how,
    })


_LETTER_RE = re.compile(r"\s[A-Z]?([a-z])$")


def _letter(name) -> str | None:
    """'ups And b' and 'ups And Ab' -> 'b'."""
    m = _LETTER_RE.search(str(name).strip())
    return m.group(1) if m else None


def duplicates(new: pd.DataFrame, existing: pd.DataFrame, sep_arcsec: float = 300.0) -> np.ndarray:
    """True for rows of `new` that are a planet already in `existing`.

    Catalogues name planets differently ('ups And b' / 'ups And Ab', 'eps Eri b' / 'eps Eridani
    b'), so identity is physical: the same host (same record, or within sep_arcsec: generous, as a
    catalogue without proper motions can place a nearby star arcminutes off) and the same
    orbit (period within 3%, else semi-major axis within 10%, else, with neither known, the same
    planet letter)."""
    from .records import unit_vectors

    dup = np.zeros(len(new), dtype=bool)
    if new.empty or existing.empty:
        return dup
    ex_idx = existing["index"].to_numpy(dtype=np.float64)
    ex_u = unit_vectors(existing["host_ra_deg"], existing["host_dec_deg"])
    ex_p = existing["period_d"].to_numpy(dtype=np.float64)
    ex_a = existing["a_au"].to_numpy(dtype=np.float64)
    ex_l = np.array([_letter(n) for n in existing["planet"]], dtype=object)
    cos_tol = np.cos(np.radians(sep_arcsec / 3600.0))
    nu = unit_vectors(new["host_ra_deg"], new["host_dec_deg"])
    for j, (i, p, a, name) in enumerate(zip(new["index"].to_numpy(dtype=np.float64), new["period_d"],
                                             new["a_au"], new["planet"])):
        same_host = (ex_idx == i) & (i >= 0)
        if np.isfinite(nu[j]).all():
            same_host |= np.nan_to_num(ex_u @ nu[j], nan=-2) >= cos_tol
        cand = np.nonzero(same_host)[0]
        if len(cand) == 0:
            continue
        if np.isfinite(p) and np.any(np.abs(ex_p[cand] - p) <= 0.03 * p):
            dup[j] = True
        elif np.isfinite(a) and np.any(np.abs(ex_a[cand] - a) <= 0.10 * a):
            dup[j] = True
        elif (not np.isfinite(p) or not np.isfinite(a)) and (lt := _letter(name)) and \
                any(ex_l[k] == lt and not (np.isfinite(ex_p[k]) and np.isfinite(p)) for k in cand):
            dup[j] = True
    return dup


def _eu(eu: pd.DataFrame, nasa_names: set[str], matcher: HostMatcher) -> pd.DataFrame:
    def known(row) -> bool:
        names = [row.get("name")] + str(row.get("alternate_names") or "").split(",")
        return any(_norm_name(n) in nasa_names for n in names if isinstance(n, str) and n.strip())

    eu = eu[eu["planet_status"].astype(str).str.lower() != "retracted"]
    eu = eu[[not known(r) for r in eu.to_dict("records")]].copy()

    def alt_number(alts, prefix):
        for a in str(alts or "").split(","):
            if (n := _catalog_number(a.strip(), prefix)) is not None:
                return n
        return None

    star_names = eu.get("star_name", pd.Series("", index=eu.index)).fillna("").astype(str)
    alts = eu.get("star_alternate_names", pd.Series("", index=eu.index)).fillna("").astype(str)
    hosts = pd.DataFrame({
        "hip": [_catalog_number(s, "HIP") or alt_number(a, "HIP") for s, a in zip(star_names, alts)],
        "hd": [_catalog_number(s, "HD") or alt_number(a, "HD") for s, a in zip(star_names, alts)],
        "names": [f"{s}|{a.replace(',', '|')}" for s, a in zip(star_names, alts)],
        "ra": eu["ra"], "dec": eu["dec"], "dist": eu.get("star_distance"), "pm": np.nan,
    }).astype(object).where(lambda d: d.notna(), None)
    hosts[["ra", "dec", "dist", "pm"]] = hosts[["ra", "dec", "dist", "pm"]].astype(float)
    idx, how = matcher.match(hosts)

    mass = pd.to_numeric(eu.get("mass"), errors="coerce")
    msini = pd.to_numeric(eu.get("mass_sini"), errors="coerce")
    return pd.DataFrame({
        "index": idx, "planet": eu["name"], "host": star_names,
        "status": eu["planet_status"].astype(str).str.lower(), "catalog": "exoplanet.eu",
        "discovery_method": eu.get("detection_type"), "disc_year": pd.to_numeric(eu.get("discovered"), errors="coerce"),
        "period_d": pd.to_numeric(eu.get("orbital_period"), errors="coerce"),
        "a_au": pd.to_numeric(eu.get("semi_major_axis"), errors="coerce"),
        "ecc": pd.to_numeric(eu.get("eccentricity"), errors="coerce"),
        "incl_deg": pd.to_numeric(eu.get("inclination"), errors="coerce"),
        "radius_earth": pd.to_numeric(eu.get("radius"), errors="coerce") * R_JUP_EARTH,
        "mass_earth": mass.fillna(msini) * M_JUP_EARTH,
        "mass_kind": np.where(mass.notna(), "mass", np.where(msini.notna(), "msini", None)),
        "eq_temp_k": pd.to_numeric(eu.get("temp_calculated"), errors="coerce"),
        "host_sp_type": eu.get("star_sp_type"),
        "host_teff_k": pd.to_numeric(eu.get("star_teff"), errors="coerce"),
        "host_radius_rsun": pd.to_numeric(eu.get("star_radius"), errors="coerce"),
        "host_mass_msun": pd.to_numeric(eu.get("star_mass"), errors="coerce"),
        "host_age_gyr": pd.to_numeric(eu.get("star_age"), errors="coerce"),
        "host_fe_h": pd.to_numeric(eu.get("star_metallicity"), errors="coerce"),
        "host_ra_deg": eu["ra"], "host_dec_deg": eu["dec"],
        "host_dist_pc": pd.to_numeric(eu.get("star_distance"), errors="coerce"), "match": how,
    })


def build(records: pd.DataFrame, simbad: pd.DataFrame, refetch: bool = False,
          include_eu: bool = True) -> tuple[pd.DataFrame, dict]:
    matcher = HostMatcher(records, simbad)
    print("  NASA confirmed planets ...", flush=True)
    nasa = fetch_nasa(refetch)
    parts = [_nasa(nasa, matcher).reindex(columns=OUT_COLUMNS)]
    print("  TESS candidates ...", flush=True)
    parts.append(_toi(fetch_toi(refetch), matcher).reindex(columns=OUT_COLUMNS))
    if include_eu:
        print("  exoplanet.eu ...", flush=True)
        try:
            nasa_names = {_norm_name(n) for n in nasa["pl_name"]}
            eu = _eu(fetch_eu(refetch), nasa_names, matcher).reindex(columns=OUT_COLUMNS)
            parts.append(eu[~duplicates(eu, parts[0])])
        except net.ServiceError as e:
            print(f"  exoplanet.eu skipped: {e}")
    # A TOI the Encyclopaedia already lists as a planet is not also a candidate.
    if len(parts) == 3:
        parts[1] = parts[1][~duplicates(parts[1], parts[2])]
    out = pd.concat([p.reindex(columns=OUT_COLUMNS) for p in parts], ignore_index=True)
    # Above ~13 Jupiter masses (deuterium burning) a companion is a brown dwarf, not a planet;
    # exoplanet.eu lists them up to 60. Minimum masses (msini) above it count too.
    out["kind"] = np.where(out["mass_earth"] >= 13 * M_JUP_EARTH, "brown dwarf", "planet")
    # exoplanet.eu also lists objects with no host star (isolated planetary-mass objects).
    no_host = out["host"].isna() | out["host"].astype(str).str.strip().isin(["", "nan", "<NA>"])
    out.loc[no_host, "kind"] = "free-floating " + out.loc[no_host, "kind"]
    out.loc[no_host, "host"] = pd.NA
    out.loc[out["planet"].astype(str).str.lower().str.startswith("exocomet"), "kind"] = "exocomet"
    out = classify(out)  # size, temperature and kind of world (planet_classes.py)
    out = _host_xyz(out)
    out["index"] = out["index"].astype("Int64").where(out["index"] >= 0)
    out = out.sort_values(["index", "host", "period_d"], na_position="last", kind="stable").reset_index(drop=True)
    stats = {
        "planets": int(len(out)),
        "by_catalog": {k: int(v) for k, v in out["catalog"].value_counts().items()},
        "by_status": {k: int(v) for k, v in out["status"].value_counts().items()},
        "by_kind": {k: int(v) for k, v in out["kind"].value_counts().items()},
        "by_size_class": {k: int(v) for k, v in out["size_class"].value_counts().items() if k},
        "by_planet_class": {k: int(v) for k, v in out["planet_class"].value_counts().items() if k},
        "matched_to_records": int(out["index"].notna().sum()),
        "host_records": int(out["index"].nunique()),
        "match_methods": {k: int(v) for k, v in out["match"].value_counts().items()},
    }
    return out, stats
