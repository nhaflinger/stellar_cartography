"""Black holes: Gaia DR4's dormant black holes, X-ray binaries with measured masses, and Sgr A*.

  Gaia DR4 (gaiadr4.bh_two_body_orbit, confidence_level 1: the 26 "solid" black holes of
      Gaia Collaboration, "Gaia DR4: Dormant black holes discovered in binaries"): a dark
      companion of a luminous star, with the full orbit (period, eccentricity, inclination,
      periastron, node, periastron epoch) and both masses. Distance 1 / (parallax corrected for
      its tentative bias), as the paper's Table 1.
  BlackCAT (Corral-Santana et al. 2016, A&A 587, A61, VizieR J/A+A/587/A61): black holes in
      X-ray transients, kept where the black hole's mass is measured (a value with errors, or a
      range narrower than a factor of 2) and the distance is known.
  Cygnus X-1 (Miller-Jones et al. 2021, Science 371, 1046), the persistent high-mass X-ray
      binary BlackCAT leaves out; and Sagittarius A* (GRAVITY Collaboration 2022, A&A 657, L12;
      position Reid & Brunthaler 2004, ApJ 616, 872).

Writes black_holes.tsv (docs/data-format.md): one row per black hole, its barycentre in
Galactic coordinates with the sky's east and north there (for orbits given on the sky), the
masses, orbit, accretion disc and, for Gaia's, the luminous companion as a star the engine
draws on its orbit.
"""

import io

import numpy as np
import pandas as pd

from .. import color, physics
from ..coords import A_G, icrs_to_galactic_xyz, radec_to_unit
from . import net, sky

NAME = "black_holes"
ATTRIBUTION = ("Black holes: Gaia DR4 (ESA/Gaia/DPAC, Gaia Collaboration: Dormant black holes discovered in "
               "binaries); BlackCAT (Corral-Santana et al. 2016, A&A 587, A61); Cygnus X-1 (Miller-Jones et al. "
               "2021, Science 371, 1046); Sgr A* (GRAVITY Collaboration 2022, A&A 657, L12)")

DR4_QUERY = (
    "SELECT source_id, gaia_black_hole_name, confidence_level, ra, dec, parallax, parallax_error, "
    "tentative_parallax_bias, phot_g_mean_mag, bp_rp, bp_rp_dereddened, abs_g_mag_dereddened, period, "
    "eccentricity, inclination, arg_periastron, pos_ascending_node, t_periastron, m1, m2, m2_lower, m2_upper, "
    "solution_type, notes FROM gaiadr4.bh_two_body_orbit WHERE confidence_level = 1")
# Gaia DR4's reference epoch, J2017.5 (TCB), as a Julian date: t_periastron counts days from it.
DR4_EPOCH_JD = 2457936.875
BLACKCAT = "J/A+A/587/A61"
MAX_MASS_RANGE = 2.0          # BlackCAT masses given as a range M1..M1u: kept if M1u / M1 is below this

# Accretion discs (engine: render/BlackHoleLens): inner edge at the innermost stable orbit
# (3 Schwarzschild radii); the outer edge a fraction of the black hole's Roche lobe.
DISC_ROCHE_FRACTION = 0.7
# Persistent sources, whose discs are bright now; the transients sit in quiescence between outbursts.
ACTIVE = {"Cygnus X-1", "GRS 1915+105"}

COMMON_NAMES = {"3A 0620-003": "A0620-00,V616 Mon", "GS 2023+338": "V404 Cygni", "H 1705-250": "V2107 Oph",
                "GRS 1124-684": "GU Mus", "XTE J1118+480": "KV UMa", "XTE J1550-564": "V381 Nor"}

EXTRA = [  # published systems BlackCAT does not list
    dict(id="cyg_x1", name="Cygnus X-1", aliases="Cyg X-1,HDE 226868,V1357 Cyg", kind="xray",
         ra="19 58 21.67575", dec="+35 12 05.7784", dist_pc=2220.0, mass=21.2, mass_lo=19.0, mass_hi=23.4,
         companion_mass=40.6, companion_type="O9.7Iab", period_d=5.599829, incl_deg=27.51,
         ref="Miller-Jones et al. 2021, Science 371, 1046",
         notes="The first black hole found (1971-72), a persistent X-ray source fed by its blue supergiant's wind."),
    dict(id="sgr_a", name="Sagittarius A*", aliases="Sgr A*,Sgr A star", kind="supermassive",
         ra="17 45 40.0409", dec="-29 00 28.118", dist_pc=8277.0, mass=4.297e6, mass_lo=4.285e6, mass_hi=4.309e6,
         ref="GRAVITY Collaboration 2022, A&A 657, L12; Reid & Brunthaler 2004, ApJ 616, 872",
         notes="The supermassive black hole at the centre of the Milky Way, weighed by the stars orbiting it; "
               "imaged by the Event Horizon Telescope in 2022. It accretes very little: a faint, hot glow."),
]


def _sexagesimal(s: str, hours: bool) -> float:
    sign = -1.0 if s.strip().startswith("-") else 1.0
    p = [abs(float(x)) for x in s.replace("+", "").replace("-", "").split()]
    v = p[0] + p[1] / 60.0 + p[2] / 3600.0
    return sign * v * (15.0 if hours else 1.0)


def _read_asu(data: bytes) -> pd.DataFrame:
    lines = [ln for ln in data.decode("utf-8", "replace").splitlines() if ln and not ln.startswith("#")]
    dashes = next(i for i, ln in enumerate(lines) if ln.startswith("-"))
    df = pd.read_csv(io.StringIO("\n".join([lines[0]] + lines[dashes + 1:])), sep="\t", dtype=str,
                     keep_default_na=False)
    return df.apply(lambda c: c.str.strip())


def _num(s) -> float:
    try:
        return float(s)
    except (TypeError, ValueError):
        return float("nan")


def fetch_dr4(refetch: bool) -> pd.DataFrame:
    path = net.cached(net.raw_dir(NAME) / "dr4_bh_two_body_orbit.csv",
                      lambda: net.get(sky.GAIA_TAP, {"REQUEST": "doQuery", "LANG": "ADQL", "FORMAT": "csv",
                                                     "QUERY": DR4_QUERY}, timeout=300), refetch)
    return pd.read_csv(path)


def fetch_blackcat(refetch: bool) -> tuple[pd.DataFrame, pd.DataFrame]:
    out = []
    for t, cols in (("tablea1", "Year,Name,Ctp,RAJ2000,DEJ2000,l_Dist,Dist,e_Dist"),
                    ("tablea4", "Name,Ctp,SpType,Porb,l_M1,M1,E_M1,e_M1,M1u,q,i,Ref")):
        params = {"-source": f"{BLACKCAT}/{t}", "-out": cols, "-out.max": "unlimited"}
        path = net.cached(net.raw_dir(NAME) / f"blackcat_{t}.tsv",
                          lambda: net.first_working(net.VIZIER_ASU, lambda u: net.get(u, params)), refetch)
        out.append(_read_asu(path.read_bytes()))
    return out[0], out[1]


def sky_axes(ra_deg, dec_deg) -> tuple[np.ndarray, np.ndarray]:
    """Galactic unit vectors of the sky's east and north at (ra, dec)."""
    ra, dec = np.radians(np.asarray(ra_deg, float)), np.radians(np.asarray(dec_deg, float))
    east = np.stack([-np.sin(ra), np.cos(ra), np.zeros_like(ra)], axis=-1)
    north = np.stack([-np.sin(dec) * np.cos(ra), -np.sin(dec) * np.sin(ra), np.cos(dec)], axis=-1)
    return east @ A_G.T, north @ A_G.T


def relative_orbit_au(m1, m2, period_d):
    """Kepler's third law: the semi-major axis of the relative orbit (AU)."""
    return np.cbrt((np.asarray(m1, float) + np.asarray(m2, float)) * (np.asarray(period_d, float) / 365.25) ** 2)


def roche_lobe(q):
    """Eggleton (1983): the Roche lobe radius of a body of mass ratio q (its mass / the other's)
    as a fraction of the separation."""
    q = np.asarray(q, float)
    q23 = q ** (2.0 / 3.0)
    return 0.49 * q23 / (0.6 * q23 + np.log1p(q ** (1.0 / 3.0)))


def dr4_rows(t: pd.DataFrame) -> pd.DataFrame:
    plx = t["parallax"] - t["tentative_parallax_bias"]
    d = 1000.0 / plx
    bprp = t["bp_rp"].fillna(1.0).to_numpy(float)
    bprp0 = t["bp_rp_dereddened"].fillna(t["bp_rp"]).fillna(1.0).to_numpy(float)
    notes = t["notes"].fillna("").astype(str)
    teff = sky.teff_from_bp_rp(bprp0)
    teff = np.where(notes.str.contains("sdB"), 28000.0, teff)      # hot subdwarfs: beyond the colour relation
    v = t["phot_g_mean_mag"].to_numpy(float) - sky.g_minus_v(np.clip(bprp, -0.5, 5.0))
    abs_v = v - 5.0 * np.log10(d) + 5.0                             # as seen (extinction in), as the star tree's
    abs_v0 = t["abs_g_mag_dereddened"].to_numpy(float) - sky.g_minus_v(np.clip(bprp0, -0.5, 5.0))
    radius = physics.radius_rsun(physics.luminosity_lsun(abs_v0, teff), teff)
    rgb = color.linear_to_srgb8(color.teff_to_linear_rgb(teff))
    name = t["gaia_black_hole_name"].str.replace("Gaia-", "Gaia ", regex=False)
    return pd.DataFrame({
        "id": t["gaia_black_hole_name"].str.lower().str.replace("-", "_"),
        "name": name,
        "aliases": "Gaia DR4 " + t["source_id"].astype(str),
        "kind": "dormant", "disc": "none",
        "ra": t["ra"], "dec": t["dec"], "dist_pc": d,
        "mass": t["m2"], "mass_lo": t["m2_lower"], "mass_hi": t["m2_upper"],
        "companion_mass": t["m1"],
        "companion_type": np.where(notes.str.contains("White Dwarf"), "white dwarf",
                                   np.where(notes.str.contains("sdB"), "hot subdwarf (sdB)", "")),
        "companion_absmag": abs_v, "companion_teff": teff, "companion_radius_rsun": radius,
        "companion_r": rgb[:, 0], "companion_g": rgb[:, 1], "companion_b": rgb[:, 2],
        "period_d": t["period"], "ecc": t["eccentricity"], "incl_deg": t["inclination"],
        "omega_deg": t["arg_periastron"], "node_deg": t["pos_ascending_node"],
        "t_peri_jd": DR4_EPOCH_JD + t["t_periastron"],
        "gaia_dr4": t["source_id"].astype(str),
        "ref": "Gaia DR4 (" + t["solution_type"].astype(str) + " orbit)",
        "notes": notes,
    })


def blackcat_rows(pos: pd.DataFrame, dyn: pd.DataFrame) -> pd.DataFrame:
    m = dyn.merge(pos.drop(columns=["Ctp"]), on="Name", how="inner")
    rows = []
    for _, r in m.iterrows():
        m1, m1u, err = _num(r["M1"]), _num(r["M1u"]), _num(r["E_M1"])
        dist = _num(r["Dist"])
        if r["l_M1"] or r["l_Dist"] or not np.isfinite(m1) or not np.isfinite(dist):
            continue  # a limit, not a measurement
        if np.isfinite(err):
            down = _num(r["e_M1"])  # E_M1 / e_M1: the errors up and down
            mass, lo, hi = m1, m1 - (down if np.isfinite(down) else err), m1 + err
        elif np.isfinite(m1u) and m1u / m1 < MAX_MASS_RANGE:
            mass, lo, hi = 0.5 * (m1 + m1u), m1, m1u
        else:
            continue
        q = _num(r["q"])
        if q > 1.0:  # given as M1 / M2 (4U 1543-475's A2V companion would weigh 30 Msun otherwise)
            q = 1.0 / q
        name = " ".join(r["Name"].split())
        rows.append(dict(
            id=name.lower().replace(" ", "_").replace("+", "p").replace("-", "m").replace(".", ""),
            name=name, aliases=",".join(x for x in [" ".join(r["Ctp"].split()).replace("N. ", "Nova "),
                                                     COMMON_NAMES.get(name, "")] if x), kind="xray",
            ra=_sexagesimal(r["RAJ2000"], True), dec=_sexagesimal(r["DEJ2000"], False), dist_pc=dist * 1000.0,
            mass=mass, mass_lo=lo, mass_hi=hi,
            companion_mass=q * mass if np.isfinite(q) else np.nan, companion_type=r["SpType"].lstrip("~>"),
            period_d=_num(r["Porb"]) / 24.0, incl_deg=_num(r["i"]),
            ref=f"BlackCAT (Corral-Santana et al. 2016); {r['Ref'].split(';')[0]}",
            notes=f"An X-ray transient, discovered in outburst in {r['Year']}." if r["Year"] else ""))
    return pd.DataFrame(rows)


def build(build_dir, refetch: bool = False) -> tuple[pd.DataFrame, dict]:
    dr4 = dr4_rows(fetch_dr4(refetch))
    pos, dyn = fetch_blackcat(refetch)
    bc = blackcat_rows(pos, dyn)
    extra = pd.DataFrame(EXTRA)
    extra["ra"] = [_sexagesimal(s, True) for s in extra["ra"]]
    extra["dec"] = [_sexagesimal(s, False) for s in extra["dec"]]
    t = pd.concat([dr4, bc, extra], ignore_index=True)

    xyz = icrs_to_galactic_xyz(t["ra"].to_numpy(float), t["dec"].to_numpy(float), t["dist_pc"].to_numpy(float))
    east, north = sky_axes(t["ra"].to_numpy(float), t["dec"].to_numpy(float))
    for k, a in enumerate("xyz"):
        t[a] = xyz[:, k]
        t[f"east_{a}"] = east[:, k]
        t[f"north_{a}"] = north[:, k]
    t["a_au"] = relative_orbit_au(t["mass"], t["companion_mass"].fillna(0.0), t["period_d"])
    t.loc[t["period_d"].isna(), "a_au"] = np.nan
    # The X-ray binaries' discs fill most of the black hole's Roche lobe; Sgr A*'s glow is
    # a few tens of Schwarzschild radii across (engine).
    xray = t["kind"] == "xray"
    q_bh = t["mass"] / t["companion_mass"]
    t["disc_outer_au"] = np.where(xray & q_bh.notna(), DISC_ROCHE_FRACTION * roche_lobe(q_bh) * t["a_au"], np.nan)
    t.loc[xray, "disc"] = np.where(t.loc[xray, "name"].isin(ACTIVE), "active", "quiet")
    t.loc[t["kind"] == "supermassive", "disc"] = "faint"
    u = radec_to_unit(t["ra"].to_numpy(float), t["dec"].to_numpy(float)) @ A_G.T
    t["l"] = np.degrees(np.arctan2(u[:, 1], u[:, 0])) % 360.0
    t["b"] = np.degrees(np.arcsin(np.clip(u[:, 2], -1, 1)))

    cols = ["id", "name", "aliases", "kind", "disc", "ra", "dec", "l", "b", "dist_pc", "x", "y", "z",
            "east_x", "east_y", "east_z", "north_x", "north_y", "north_z", "mass", "mass_lo", "mass_hi",
            "companion_mass", "companion_type", "companion_absmag", "companion_teff", "companion_radius_rsun",
            "companion_r", "companion_g", "companion_b", "period_d", "ecc", "incl_deg", "omega_deg", "node_deg",
            "t_peri_jd", "a_au", "disc_outer_au", "gaia_dr4", "ref", "notes"]
    for c in cols:
        if c not in t:
            t[c] = np.nan
    t = t[cols]
    for c in ("companion_r", "companion_g", "companion_b"):
        t[c] = t[c].astype("Int64")
    for _, r in t.iterrows():
        orbit = f", P {r['period_d']:.1f} d" if np.isfinite(r["period_d"]) else ""
        print(f"  {r['name']}: {r['mass']:.4g} Msun, {r['dist_pc']:.0f} pc{orbit}, disc {r['disc']}")
    stats = {"black_holes": int(len(t)), "gaia_dr4": int(len(dr4)), "blackcat": int(len(bc)), "other": int(len(extra))}
    return t, stats
