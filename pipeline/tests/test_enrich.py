"""Offline tests for the enrichment parsers and matchers (no network)."""

import numpy as np
import pandas as pd

from sc_pipeline.enrich import write_tsv
from sc_pipeline.enrich.planets import _letter, duplicates
from sc_pipeline.enrich.doubles import _pair_key, parse_orb6, read_asu_tsv
from sc_pipeline.enrich.records import gliese_ident, identifiers, match_positions
from sc_pipeline.enrich.simbad import parse_ids

SIRIUS_ORB6 = (
    "064508.92-164258.0 06451-1643 AGC   1AB       5423  48915  32349  -1.47   8.44     50.1284  y   0.0043"
    "     7.4957 a  0.0025  136.336    0.040   45.400     0.071   1994.5715  y   0.0058   0.59142  0.00037"
    "  149.161    0.075  2000 2016 2 n BdH2017  wds06451-1643a.png"
)
PROXIMA_ORB6 = (
    "143940.90-605006.5 14396-6050 LDS 494AC      .     128620  71683   0.14  12.7    5470.      c 530.  "
    "     188.62   M 11.92    107.6      1.9    126.        5.      2850.      c  50.       0.50     0.09  "
    "    72.3      7.7    2000      5 n Krv2017  wds14396-6050f.png"
)


def test_gliese_ident():
    assert gliese_ident("Gl 559A") == "GJ 559 A"
    assert gliese_ident("GJ 1002") == "GJ 1002"
    assert gliese_ident("Gl 42.1") == "GJ 42.1"
    assert gliese_ident("NN 3001") == "GJ 3001"
    assert gliese_ident("") is None and gliese_ident(None) is None


def test_identifiers_use_simbad_padding():
    t = pd.DataFrame({"index": [0], "hip": pd.array([32349], "Int64"), "hd": pd.array([48915], "Int64"),
                      "hr": pd.array([2491], "Int64"), "gl": pd.array(["Gl 244A"], "string")})
    ids = dict(zip(identifiers(t)["ident"], identifiers(t)["prio"]))
    assert ids == {"HIP 32349": 0, "GJ 244 A": 1, "HD  48915": 2, "HR  2491": 2}


def test_parse_ids():
    p = parse_ids("NAME Proxima Centauri|HIP 70890|Gaia DR3 5853498713190525696|TIC 388857263|"
                  "TIC 1019422535|WDS J14396-6050C|GJ 551|LHS    49|NAME Proxima")
    assert p["gaia_dr3"] == "5853498713190525696"
    assert p["tic"] == ["388857263", "1019422535"]
    assert (p["wds"], p["wds_comp"]) == ("14396-6050", "C")
    assert p["names"] == ["Proxima Centauri", "Proxima"]
    assert p["aliases"][0] == "NAME Proxima Centauri" and "LHS 49" in p["aliases"]


def test_orb6_units_and_columns():
    d = parse_orb6("\n".join([SIRIUS_ORB6, PROXIMA_ORB6]))
    s, p = d.iloc[0], d.iloc[1]
    assert s["wds"] == "06451-1643" and s["period_yr"] == 50.1284 and s["a_arcsec"] == 7.4957
    assert s["ecc"] == 0.59142 and s["grade"] == 2 and s["orbit_ref"] == "BdH2017"
    assert p["period_yr"] == 547000.0            # 5470 centuries
    assert np.isclose(p["a_arcsec"], 188.62 * 60)  # arcminutes


def test_pair_keys_agree_between_wds_and_orb6():
    assert _pair_key("AGC   1", "AB") == _pair_key("AGC   1AB", "") == _pair_key("AGC   1", "") == "AGC1"
    assert _pair_key("LDS 494", "AC") == _pair_key("LDS 494AC", "") == "LDS494AC"
    assert _pair_key("SCZ   1", "Ca,Cb") == "SCZ1CaCb"


def test_read_asu_tsv():
    text = b"#comment\nWDS\tDisc\n \t \n---\t---\n06451-1643\tAGC   1\n"
    d = read_asu_tsv(text)
    assert d.to_dict("records") == [{"WDS": "06451-1643", "Disc": "AGC   1"}]


def test_match_positions_with_distance_check():
    rec_ra, rec_dec, rec_d = np.array([10.0, 10.001, 50.0]), np.array([20.0, 20.0, -5.0]), np.array([5.0, 100.0, 7.0])
    # Target 2" from record 0 and ~1.4" from record 1, but at record 0's distance.
    m = match_positions(rec_ra, rec_dec, rec_d, [10.0005], [20.0], [5.2], tol_arcsec=3.0)
    assert m.tolist() == [0]
    assert match_positions(rec_ra, rec_dec, rec_d, [80.0], [0.0], [np.nan], 3.0).tolist() == [-1]


def test_write_tsv(tmp_path):
    df = pd.DataFrame({"index": [0.0, np.nan], "name": ["a\tb", None], "x": [1.5, 2.0]})
    write_tsv(df, tmp_path / "t.tsv")
    assert (tmp_path / "t.tsv").read_text() == "index\tname\tx\n0\ta b\t1.5\n\t\t2.0\n"


def test_planet_letters():
    assert _letter("ups And b") == _letter("ups And Ab") == "b"
    assert _letter("GJ 570 D") is None and _letter("TOI-700.01") is None


def test_duplicates_by_host_and_orbit():
    nasa = pd.DataFrame({"index": [5.0, 5.0], "planet": ["eps Eri b", "x c"], "host_ra_deg": [53.23, 53.23],
                         "host_dec_deg": [-9.46, -9.46], "period_d": [2680.0, 40.0], "a_au": [3.53, np.nan]})
    eu = pd.DataFrame({
        "index": [5.0, 5.0, np.nan, np.nan],
        "planet": ["eps Eridani b", "eps Eridani c", "Far b", "Moved b"],
        "host_ra_deg": [53.23, 53.23, 120.0, 53.25],   # 'Moved': same star, 72" away (no proper motion)
        "host_dec_deg": [-9.46, -9.46, 10.0, -9.46],
        "period_d": [2674.0, 9000.0, 2680.0, 40.5], "a_au": [np.nan] * 4})
    assert duplicates(eu, nasa).tolist() == [True, False, False, True]


# ---- Solar System -------------------------------------------------------------------------

from sc_pipeline.enrich.solar import (abs_mag_from_size, parse_planet_elements, parse_planet_phys,  # noqa: E402
                                      parse_sat_elements, sbdb_elements)

PLANET_PAGE = """<h4>Table 1</h4><pre>
               a              e               I                L            long.peri.      long.node.
-----------------------------------------------------------------------------------------------------------
Mercury   0.38709927      0.20563593      7.00497902      252.25032350     77.45779628     48.33076593
          0.00000037      0.00001906     -0.00594749   149472.67411175      0.16047689     -0.12534081
Venus     0.72333566      0.00677672      3.39467605      181.97909950    131.60246718     76.67984255
          0.00000390     -0.00004107     -0.00078890    58517.81538729      0.00268329     -0.27769418
EM Bary   1.00000261      0.01671123     -0.00001531      100.46457166    102.93768193      0.0
          0.00000562     -0.00004392     -0.01294668    35999.37244981      0.32327364      0.0
Mars      1.52371034      0.09339410      1.84969142       -4.55343205    -23.94362959     49.55953891
          0.00001847      0.00007882     -0.00813131    19140.30268499      0.44441088     -0.29257343
Jupiter   5.20288700      0.04838624      1.30439695       34.39644051     14.72847983    100.47390909
         -0.00011607     -0.00013253     -0.00183714     3034.74612775      0.21252668      0.20469106
Saturn    9.53667594      0.05386179      2.48599187       49.95424423     92.59887831    113.66242448
         -0.00125060     -0.00050991      0.00193609     1222.49362201     -0.41897216     -0.28867794
Uranus   19.18916464      0.04725744      0.77263783      313.23810451    170.95427630     74.01692503
         -0.00196176     -0.00004397     -0.00242939      428.48202785      0.40805281      0.04240589
Neptune  30.06992276      0.00859048      1.77004347      -55.12002969     44.96476227    131.78422574
          0.00026291      0.00005105      0.00035372      218.45945325     -0.32241464     -0.00508664
</pre>"""

SAT_PAGE = """<table id="sat_elem"><tr><th>ID</th><th>Planet</th><th>Satellite</th><th>Code</th><th>Ephemeris</th>
<th>Frame</th><th>Epoch (TDB)</th><th>a (km)</th><th>e</th><th>&omega; (deg)</th><th>M (deg)</th><th>i (deg)</th>
<th>node (deg)</th><th>P (days)</th><th>P apsis (yr)</th><th>P node (yr)</th><th>R.A. (deg)</th><th>Dec. (deg)</th>
<th>Tilt (deg)</th><th>Ref.</th></tr>
<tr><td>0</td><td>Earth</td><td>Moon</td><td>301</td><td>DE405</td><td>ecliptic</td><td>2000-01-01.5</td><td>384400.</td>
<td>0.0554</td><td>318.15</td><td>135.27</td><td>5.16</td><td>125.08</td><td>27.322</td><td>5.997</td><td>18.600</td>
<td></td><td></td><td></td><td>n/a</td></tr></table>"""


def test_parse_planet_elements_maps_em_bary_to_earth():
    t = parse_planet_elements(PLANET_PAGE)
    assert list(t["name"]) == ["Mercury", "Venus", "Earth", "Mars", "Jupiter", "Saturn", "Uranus", "Neptune"]
    earth = t[t["name"] == "Earth"].iloc[0]
    assert earth["a"] == 1.00000261 and earth["L_dot"] == 35999.37244981


def test_planet_rows_give_earths_j2000_position():
    """Elements -> heliocentric ecliptic position, against JPL Horizons for 2000-01-01 12:00 TDB
    (Earth-Moon barycentre (-0.1771, 0.9672) AU; Jupiter (4.0012, 2.9385, -0.1015) AU)."""
    import math

    t = parse_planet_elements(PLANET_PAGE).set_index("name")

    def pos(e):
        M = math.radians(e.L - e.varpi)
        E = M
        for _ in range(20):
            E = E - (E - e.e * math.sin(E) - M) / (1 - e.e * math.cos(E))
        xp, yp = e.a * (math.cos(E) - e.e), e.a * math.sqrt(1 - e.e ** 2) * math.sin(E)
        w, O, i = math.radians(e.varpi - e.Omega), math.radians(e.Omega), math.radians(e.I)
        x = (math.cos(w) * math.cos(O) - math.sin(w) * math.sin(O) * math.cos(i)) * xp + \
            (-math.sin(w) * math.cos(O) - math.cos(w) * math.sin(O) * math.cos(i)) * yp
        y = (math.cos(w) * math.sin(O) + math.sin(w) * math.cos(O) * math.cos(i)) * xp + \
            (-math.sin(w) * math.sin(O) + math.cos(w) * math.cos(O) * math.cos(i)) * yp
        z = math.sin(w) * math.sin(i) * xp + math.cos(w) * math.sin(i) * yp
        return x, y, z

    ex, ey, _ = pos(t.loc["Earth"])
    assert abs(ex - -0.1771) < 2e-3 and abs(ey - 0.9672) < 2e-3
    # Table 1 is good to a few hundred arcseconds for Jupiter: 0.01 AU at 5 AU is ~400".
    jx, jy, jz = pos(t.loc["Jupiter"])
    assert abs(jx - 4.0012) < 1e-2 and abs(jy - 2.9385) < 1e-2 and abs(jz - -0.1015) < 1e-2


def test_parse_sat_elements():
    t = parse_sat_elements(SAT_PAGE)
    moon = t[t["Satellite"] == "Moon"].iloc[0]
    assert moon["Frame"] == "ecliptic" and moon["P node (yr)"] == "18.600"


def test_parse_planet_phys_units():
    page = """<table class="planet-phys-par"><tr><th>Planet</th><th>Equatorial Radius</th><th>Mean Radius</th>
<th>Mass</th><th>Bulk Density</th><th>Sidereal Rotation Period</th><th>Sidereal Orbital Period</th><th>V(1,0)</th>
<th>Geometric Albedo</th><th>g</th><th>v</th></tr>
<tr><td></td><td>(km)</td><td>(km)</td><td>(&times;10<sup>24</sup> kg)</td><td></td><td>(d)</td><td>(y)</td><td></td>
<td></td><td></td><td></td></tr>
<tr><td>Venus</td><td>6051.8 [ D ] &plusmn;1.0</td><td>6051.8</td><td>4.86731 [ G ]</td><td>5.243</td>
<td>-243.018 [ C ]</td><td>0.615</td><td>-4.47</td><td>0.65</td><td>8.87</td><td>10.36</td></tr></table>"""
    v = parse_planet_phys(page).iloc[0]
    assert abs(v["mass_kg"] / 4.86731e24 - 1) < 1e-12 and v["rot_period_h"] == -243.018 * 24 and v["albedo"] == 0.65


def test_sbdb_elements_and_size_magnitude():
    js = {"orbit": {"epoch": "2461200.5", "elements": [
        {"name": "a", "value": "2.765"}, {"name": "e", "value": "0.0797"}, {"name": "i", "value": "10.59"},
        {"name": "om", "value": "80.25"}, {"name": "w", "value": "73.29"}, {"name": "ma", "value": "274.4"},
        {"name": "n", "value": "0.2143"}]},
          "phys_par": [{"name": "diameter", "value": "939.4"}, {"name": "GM", "value": "62.6284"}]}
    el = sbdb_elements(js)
    assert el["radius_km"] == 939.4 / 2 and abs(el["mass_kg"] - 9.384e20) / 9.384e20 < 1e-3
    # The Moon: D = 3474.8 km, p = 0.12 -> H ~ +0.2
    assert abs(abs_mag_from_size(1737.4, 0.12) - 0.215) < 0.01


def test_refit_moon_recovers_a_synthetic_orbit():
    """A moon whose table elements are off in plane, phase, rate, eccentricity and sense of motion
    is refitted to a 'true' orbit given only as positions."""
    import numpy as np

    from sc_pipeline.enrich.solar import REFIT_EPOCH_JD, phase_error_deg, position_icrs, refit_moon

    true = {"frame": "laplace", "ref_pole_ra_deg": 257.3, "ref_pole_dec_deg": -15.2, "epoch_jd": REFIT_EPOCH_JD,
            "a_au": 0.0029, "ecc": 0.03, "incl_deg": 179.5, "node_deg": 40.0, "peri_deg": 100.0,
            "mean_anom_deg": 40.0, "a_rate_au_d": 0.0, "ecc_rate_d": 0.0, "incl_rate_deg_d": 0.0,
            "node_rate_deg_d": 0.002, "peri_rate_deg_d": 0.003, "mean_motion_deg_d": 41.35}
    table = dict(true, epoch_jd=2451545.0, ecc=0.01, incl_deg=0.5, node_deg=10.0, peri_deg=0.0,
                 mean_anom_deg=200.0, mean_motion_deg_d=41.351, node_rate_deg_d=-0.002)
    fit = refit_moon(table, lambda jds: np.array([position_icrs(true, jd) for jd in jds]))
    assert fit["epoch_jd"] == REFIT_EPOCH_JD
    assert abs(fit["incl_deg"] - 179.5) < 1e-3 and fit["node_rate_deg_d"] > 0
    assert abs(fit["ecc"] - 0.03) < 1e-3
    assert abs(fit["mean_motion_deg_d"] - 41.35) < 1e-5
    for jd in (REFIT_EPOCH_JD - 3000, REFIT_EPOCH_JD, REFIT_EPOCH_JD + 3000):
        assert abs(phase_error_deg(fit, jd, position_icrs(true, jd))) < 0.2


def test_moon_map_conversion(tmp_path):
    """Longitude from the GeoTIFF tie point, no-data filled with the mean, colour calibrated."""
    from PIL import Image, TiffImagePlugin

    from sc_pipeline.enrich.solar_maps import MapSource, to_engine_map

    w, h = 64, 32
    a = np.full((h, w), 100, np.uint8)
    a[:, :8] = 200          # a bright strip at longitude 0..45 deg east
    a[: h // 4, 32:] = 0     # unimaged
    ifd = TiffImagePlugin.ImageFileDirectory_v2()
    ifd[33550] = (1.0, 1.0, 0.0)                    # pixel scale (m)
    ifd[33922] = (0.0, 0.0, 0.0, 0.0, h / 2, 0.0)   # left edge at x = 0 m: longitude 0
    src = tmp_path / "src.tif"
    Image.fromarray(a).save(src, tiffinfo=ifd)
    out = tmp_path / "out.jpg"
    to_engine_map(src, out, MapSource("x", "test"), (200, 100, 50))

    m = np.asarray(Image.open(out).convert("RGB"), dtype=float)
    assert m.shape == (h, w, 3)
    # Longitude 0 moved to the centre: the strip now starts at the middle column.
    assert m[h // 2, w // 2 + 3, 0] > m[h // 2, 3, 0] + 30
    # The unimaged corner (now at the left) is flat, and the map is tinted toward the target.
    corner = m[1 : h // 4 - 1, 2:30]
    assert corner.std(axis=(0, 1)).max() < 3
    assert m[..., 0].mean() > m[..., 1].mean() > m[..., 2].mean()


def test_synthetic_surface_is_repeatable_tinted_and_varied():
    """Illustrative maps: the same on every build, their mean is the body's colour, and they
    carry the sources' brightness variations (no flat fill where a source was unimaged)."""
    from sc_pipeline.enrich.solar_maps import _area_weights, _srgb_to_linear
    from sc_pipeline.enrich.solar_synth import _feathered, synthesize

    rng = np.random.default_rng(1)
    w, h = 128, 64
    lum = 1.0 + 0.3 * rng.standard_normal((h, w))
    weight = np.ones((h, w))
    weight[: h // 3] = 0.0  # a source imaged only in its south
    sources = {"Pluto": (lum, _feathered(weight)), "Triton": (lum[::-1].copy(), _feathered(weight))}

    a = synthesize("Test", sources, (200, 150, 100), 0.8, w=w)
    b = synthesize("Test", sources, (200, 150, 100), 0.8, w=w)
    assert a.shape == (h, w, 3)
    assert np.array_equal(a, b)
    area = np.broadcast_to(_area_weights(h), (h, w))
    mean = (a * area[..., None]).sum(axis=(0, 1)) / area.sum()
    assert np.allclose(mean, _srgb_to_linear(np.array([200, 150, 100]) / 255.0), rtol=0.02)
    # Variation everywhere: no 8 x 8 block is flat.
    rel = a[..., 0] / mean[0]
    blocks = rel.reshape(h // 8, 8, w // 8, 8).std(axis=(1, 3))
    assert blocks.min() > 0.02
    assert not np.array_equal(a, synthesize("Other", sources, (200, 150, 100), 0.8, w=w))


def test_parse_pck_keeps_the_last_assignment_and_skips_text():
    from sc_pipeline.enrich.solar import parse_pck, pck_radii, pck_rotation

    text = r"""Text outside data blocks: BODY1_RADII = ( 9 9 9 ) is ignored.
\begindata
   BODY807_POLE_RA = ( 299.36 0. 0. )
   BODY807_POLE_DEC = ( 43.45 0. 0. )
   BODY807_PM = ( 179.41 +649.0534470 0. )
   BODY807_RADII = ( 104 --- 89 )
\begintext
More text.
\begindata
   BODY807_RADII = ( 96 96 96 )
   BODY2000433_RADII = ( 1.7D1 5.5 5.5 )
"""
    pck = parse_pck(text)
    assert "BODY1_RADII" not in pck
    assert pck_radii(pck, "807") == (96.0, 96.0, 96.0) and pck_radii(pck, "2000433") == (17.0, 5.5, 5.5)
    assert pck_rotation(pck, "807") == (299.36, 43.45, 179.41, 649.0534470)
    assert pck_rotation(pck, "2000433") is None


def test_sbdb_object_naif_ids_and_hyperbolic_motion():
    from sc_pipeline.enrich.solar import sbdb_elements, sbdb_object

    eros = {"object": {"kind": "an", "spkid": "20000433", "orbit_class": {"code": "AMO"}}}
    assert sbdb_object(eros) == {"kind": "an", "orbit_class": "AMO", "spkid": "2000433"}
    assert sbdb_object({"object": {"kind": "cn", "spkid": "1000012", "orbit_class": {"code": "JFc"}}})["spkid"] == "1000012"
    # A hyperbolic orbit without n or ma: n = k / |a|^1.5, M from the time of perihelion.
    js = {"orbit": {"epoch": "2460000.5", "elements": [
        {"name": "a", "value": "-1.0"}, {"name": "e", "value": "1.2"}, {"name": "i", "value": "120"},
        {"name": "om", "value": "24"}, {"name": "w", "value": "241"}, {"name": "tp", "value": "2459990.5"}]}}
    el = sbdb_elements(js)
    assert abs(el["mean_motion_deg_d"] - 0.9856076686) < 1e-9
    assert abs(el["mean_anom_deg"] - 9.856076686) < 1e-6


def test_small_body_categories():
    from sc_pipeline.enrich.solar import classify

    def el(a, e, i=5.0, node=0.0, peri=0.0, ma=0.0):
        return {"a_au": a, "ecc": e, "incl_deg": i, "node_deg": node, "peri_deg": peri, "mean_anom_deg": ma}

    assert classify("Ida", "an", "MBA", el(2.86, 0.05), 0.0) == ("asteroid", "outer main belt")
    assert classify("Gaspra", "an", "MBA", el(2.21, 0.17), 0.0) == ("asteroid", "inner main belt")
    assert classify("Hilda", "an", "OMB", el(3.97, 0.14), 0.0)[1] == "Hilda (3:2 resonance with Jupiter)"
    assert classify("Eros", "an", "AMO", el(1.46, 0.22), 0.0)[1] == "near-Earth asteroid (Amor)"
    # Trojans: L4 leads Jupiter by about 60 degrees, L5 trails it.
    assert classify("T", "an", "TJN", el(5.2, 0.1, ma=70.0), 10.0)[1] == "Jupiter trojan (leading, L4)"
    assert classify("T", "an", "TJN", el(5.2, 0.1, ma=310.0), 10.0)[1] == "Jupiter trojan (trailing, L5)"
    assert classify("Chiron", "an", "CEN", el(13.7, 0.38), 0.0) == ("centaur", "centaur")
    assert classify("Pluto", "an", "TNO", el(39.6, 0.25, 17.0), 0.0) == ("dwarf planet", "plutino (3:2 resonance with Neptune)")
    assert classify("Arrokoth", "an", "TNO", el(44.1, 0.04, 2.4), 0.0)[1] == "cold classical Kuiper belt"
    assert classify("Haumea", "an", "TNO", el(43.1, 0.19, 28.2), 0.0) == ("dwarf planet", "hot classical Kuiper belt")
    assert classify("Eris", "an", "TNO", el(67.9, 0.44, 44.0), 0.0)[1] == "scattered disc"
    assert classify("Sedna", "an", "TNO", el(544.0, 0.86, 11.9), 0.0)[1] == "sednoid (detached)"
    assert classify("67P", "cn", "JFc", el(3.46, 0.64), 0.0) == ("comet", "Jupiter-family comet")
    assert classify("1I", "au", "HYA", el(-1.27, 1.2), 0.0)[0] == "interstellar object"


def test_fit_libration_recovers_a_periodic_term():
    """A moon whose true longitude librates (period 790 d, 26 deg) and whose refitted mean motion is
    a little off: the offset, rate and term are recovered."""
    import math

    import numpy as np

    from sc_pipeline.enrich.solar import REFIT_EPOCH_JD, fit_libration, phase_error_deg, position_icrs

    base = {"frame": "ecliptic", "ref_pole_ra_deg": math.nan, "ref_pole_dec_deg": math.nan,
            "epoch_jd": REFIT_EPOCH_JD, "a_au": 0.0025, "ecc": 0.0, "incl_deg": 0.2, "node_deg": 10.0,
            "peri_deg": 0.0, "mean_anom_deg": 30.0, "a_rate_au_d": 0.0, "ecc_rate_d": 0.0, "incl_rate_deg_d": 0.0,
            "node_rate_deg_d": 0.0, "peri_rate_deg_d": 0.0, "mean_motion_deg_d": 131.53}
    true = dict(base, libration_period_d=790.0, libration_sin1_deg=20.0, libration_cos1_deg=-16.0,
                libration_sin2_deg=0.0, libration_cos2_deg=0.0, libration_sin3_deg=1.5, libration_cos3_deg=0.0)
    guess = dict(base, mean_anom_deg=25.0, mean_motion_deg_d=131.5302)
    fit = fit_libration(guess, lambda jds: np.array([position_icrs(true, jd) for jd in jds]))
    assert abs(fit["libration_period_d"] - 790.0) <= 2.0
    for jd in np.arange(REFIT_EPOCH_JD - 5000, REFIT_EPOCH_JD, 137.0):
        assert abs(phase_error_deg(fit, jd, position_icrs(true, jd))) < 0.5


def test_horizons_ephemeris_end():
    from sc_pipeline.enrich.solar import _epoch_jd, horizons_ephemeris_end

    msg = 'Horizons gave no vectors for 635: \nNo ephemeris for target "Daphnis" after A.D. 2018-JAN-17 00:00:00.0000 TDB'
    assert horizons_ephemeris_end(msg) == _epoch_jd("2018-01-17")
    assert horizons_ephemeris_end("some other error") is None


# ---- shape models -------------------------------------------------------------------------

def _tetra():
    v = np.array([[0.0, 0.0, 0.0], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]])
    f = np.array([[0, 2, 1], [0, 1, 3], [0, 3, 2], [1, 2, 3]])  # outward
    return v, f


def test_shape_readers_agree_and_wind_outward():
    from sc_pipeline.enrich.solar_shapes import clean, read_obj, read_plate, read_vertfacet, read_vrml, signed_volume

    v, f = _tetra()
    inward = f[:, ::-1]
    plate = "4 4\n" + "".join(f"{x} {y} {z}\n" for x, y, z in v) + "".join(f"{a} {b} {c}\n" for a, b, c in inward)
    vertfacet = "4\n" + "".join(f"{k + 1} {x} {y} {z}\n" for k, (x, y, z) in enumerate(v)) + "4\n" + \
        "".join(f"{k + 1} {a + 1} {b + 1} {c + 1}\n" for k, (a, b, c) in enumerate(f))
    obj = "# c\n" + "".join(f"v {x} {y} {z}\n" for x, y, z in v) + "".join(f"f {a + 1}/1 {b + 1} {c + 1}\n" for a, b, c in f)
    vrml = "#VRML V2.0\nShape { geometry IndexedFaceSet { coord Coordinate { point [ " + \
        ", ".join(f"{x} {y} {z}" for x, y, z in v) + " ] } coordIndex [ " + \
        " ".join(f"{a}, {b}, {c}, -1," for a, b, c in f) + " ] } }"
    for text, reader in ((plate, read_plate), (vertfacet, read_vertfacet), (obj, read_obj), (vrml, read_vrml)):
        vv, ff = clean(*reader(text))
        assert abs(signed_volume(vv, ff) - 1.0 / 6.0) < 1e-12, reader.__name__


def test_grid_shape_is_a_closed_body_with_the_right_volume():
    from sc_pipeline.enrich.solar_shapes import ShapeSource, clean, read_shape, shape_stats

    # A 2-deg grid of a sphere of radius 5 km (lon lat r, with both 0 and 360 written, as Stooke's).
    rows = [f"{lon} {lat} 5.0" for lat in range(-90, 91, 2) for lon in range(0, 361, 2)]
    import tempfile
    from pathlib import Path

    with tempfile.TemporaryDirectory() as d:
        p = Path(d) / "grid.tab"
        p.write_text("\n".join(rows))
        v, f = clean(*read_shape(p, ShapeSource("", "grid_lonlat", "", west=True)))
    st = shape_stats(v, f)
    assert abs(st["radius_km"] - 5.0) < 0.01 and abs(st["shape_c_km"] - 5.0) < 1e-9
    # Closed: every edge is shared by exactly two triangles, in opposite directions.
    edges = {(int(a), int(b)) for t in f for a, b in ((t[0], t[1]), (t[1], t[2]), (t[2], t[0]))}
    assert all((b, a) in edges for a, b in edges) and len(edges) == 3 * len(f)


def test_grid_longitude_direction():
    """A bump at 90 deg west lies on -y (east-positive body frame); at 90 deg east, on +y."""
    from sc_pipeline.enrich.solar_shapes import read_grid

    def bump_y(west):
        text = "\n".join(f"{lat} {lon} {7.0 if (lat, lon) == (0, 90) else 5.0}"
                         for lat in range(-90, 91, 10) for lon in range(0, 360, 10))
        v, _ = read_grid(text, lon_first=False, west=west)
        return v[np.argmax(np.linalg.norm(v, axis=1))][1]

    assert bump_y(west=True) < -6.9 and bump_y(west=False) > 6.9


# ---- exoplanet classes --------------------------------------------------------------------

def test_planet_classes():
    from sc_pipeline.enrich.planet_classes import classify, planet_class, radius_from_mass

    assert abs(radius_from_mass(1.0) - 1.008) < 1e-3
    assert abs(radius_from_mass(2.04 - 1e-9) - radius_from_mass(2.04)) < 1e-6  # continuous at the joins
    assert 12.0 < radius_from_mass(317.8) < 15.0
    df = pd.DataFrame({
        "planet": ["rocky hot", "55 Cnc e", "K2-18 b", "eps Eri b", "msini only", "temperate Earth", "brown"],
        "kind": ["planet"] * 6 + ["brown dwarf"],
        "radius_earth": [1.1, 1.875, 2.37, np.nan, np.nan, 1.0, np.nan],
        "mass_earth": [1.2, 7.99, 8.9, 2.0 * 317.83, 5.0, np.nan, 9000.0],
        "mass_kind": ["mass", "mass", "mass", "mass", "msini", None, "mass"],
        "density_gcc": [5.0, 6.66, 3.6, np.nan, np.nan, np.nan, np.nan],
        "eq_temp_k": [1500.0, 1958.0, 284.0, 112.0, np.nan, np.nan, np.nan],
        "insol_earth": [np.nan] * 4 + [100.0, 1.0, np.nan],
    })
    out = classify(df).set_index("planet")
    assert out.loc["rocky hot", "planet_class"] == "lava world"
    assert out.loc["55 Cnc e", "size_class"] == "super-Earth"  # dense: rocky, though above the valley
    assert out.loc["K2-18 b", "planet_class"] == "temperate mini-Neptune"
    assert out.loc["eps Eri b", "planet_class"] == "cold super-Jupiter"
    assert out.loc["msini only", "size_class"] == "mini-Neptune" and out.loc["msini only", "radius_est_earth"] > 1.75
    assert abs(out.loc["msini only", "eq_temp_est_k"] - 278.6 * 100 ** 0.25) < 1e-9
    assert out.loc["temperate Earth", "planet_class"] == "temperate Earth-size world"
    assert out.loc["brown", "planet_class"] == ""
    assert planet_class("Neptune-size", "cold") == "ice giant"
    assert planet_class("Jupiter-size", "ultra-hot") == "ultra-hot Jupiter"


def test_exoplanet_styles_cover_every_class():
    from sc_pipeline.enrich import exo_maps
    from sc_pipeline.enrich.planet_classes import SIZE_EDGES, TEMP_EDGES, planet_class

    sizes = [s for _, s in SIZE_EDGES] + ["super-Jupiter"]
    temps = [""] + [t for _, t in TEMP_EDGES]
    classes = {planet_class(s, t) for s in sizes for t in temps}
    table = exo_maps.style_table(classes)
    assert set(table["planet_class"]) == classes
    styles = dict(zip(table["planet_class"], table["style"]))
    assert styles["lava world"] == "lava"
    assert styles["temperate Earth-size world"] == "rock_hazy"
    assert styles["cold super-Earth"] == "ice"
    assert styles["ice giant"] == "ice_giant"
    assert styles["hot Jupiter"] == "giant_hot"
    assert styles["ultra-hot Saturn"] == "giant_ultrahot"
    assert styles["warm super-Jupiter"] == "giant_warm"
    assert styles["cold Saturn"] == "saturnian"
    assert styles["hot mini-Neptune"] == "neptune_hot"
    assert set(table["style"]) <= set(exo_maps.STYLES)


def test_stirred_bands_keep_mean_and_are_deterministic():
    import numpy as np
    from sc_pipeline.enrich import exo_maps

    lum = 1.0 + 0.3 * np.sin(np.linspace(0, 12, 64))[:, None] * np.ones((64, 128))
    a = exo_maps.stirred_bands("x", lum, 0.5, w=128)
    b = exo_maps.stirred_bands("x", lum, 0.5, w=128)
    area = np.cos(np.radians(90 - (np.arange(64) + 0.5) * 180 / 64))[:, None]
    assert np.allclose(a, b)
    assert abs(float((a * area).sum() / (area.sum() * 128)) - 1.0) < 1e-6


def test_sky_dome_surface_brightness():
    """A bin holding one V = 10 star of BP-RP ~ 0.8 has the surface brightness 10 + 2.5 log10(area)."""
    import numpy as np
    import pandas as pd
    from sc_pipeline.enrich import sky

    c = 0.8
    g_mag = 10.0 + sky.g_minus_v(c)
    g = 10 ** (-0.4 * (g_mag - sky.ZP_G))
    rp = 1.0
    bp = rp * 10 ** (-0.4 * (c - (sky.ZP_BP - sky.ZP_RP)))
    W, H = 360, 180
    il, ib = np.meshgrid(np.arange(W), np.arange(H))  # every 1-deg bin holds the same star: uniform
    t = pd.DataFrame({"il": il.ravel(), "ib": ib.ravel(), "n": 1, "g": g, "bp": bp, "rp": rp})
    img, stats = sky.make_dome(t, 1)
    j = 90  # the equator: bin area 1 deg x (sin 1 deg) rad
    area = np.radians(1.0) * np.sin(np.radians(1.0)) * (180 / np.pi * 3600) ** 2
    expected = 10.0 + 2.5 * np.log10(area)
    got = sky.MAG_ZERO - 2.5 * np.log10(img[j, 100, :3].max())
    assert abs(got - expected) < 0.02
    assert img[..., 3].max() == 0


def test_healpix_nested_faces():
    """ang2pix_nest puts points on the right base faces (polar caps 0-3 and 8-11, equator 4-7)."""
    import numpy as np
    from sc_pipeline.enrich import sky

    theta = np.array([0.3, 0.3, np.pi / 2, np.pi - 0.3, np.pi / 2, 0.0, np.pi])
    phi = np.array([0.1, 1.7, 0.0, 0.1, np.pi / 4, 0.0, 0.0])
    assert sky.ang2pix_nest(1, theta, phi).tolist() == [0, 1, 4, 8, 5, 0, 8]
    # Every nested pixel of a finer map is inside its face's block.
    p = sky.ang2pix_nest(8, theta, phi)
    assert (p // 64).tolist() == [0, 1, 4, 8, 5, 0, 8]


def test_emission_color_is_pink():
    from sc_pipeline.enrich import sky

    rgb, per_rayleigh = sky.emission_color()
    assert rgb[0] == 1.0 and rgb[2] > rgb[1]  # red with blue (H-beta) over green
    import numpy as np
    assert 31.0 < -2.5 * np.log10(per_rayleigh) < 32.5


def test_nebula_image_orientation():
    """North up and east left with north_deg 0; north turned clockwise with north_deg 90."""
    from sc_pipeline.enrich import nebulae
    place = {"ra": 83.8, "dec": -5.4, "width_arcmin": 60.0, "north_deg": 0.0}
    w, h = 600, 400
    x, y = nebulae.sky_to_pixel([83.8, 83.8, 83.9], [-5.4, -5.3, -5.4], place, w, h)
    assert np.allclose([x[0], y[0]], [w / 2, h / 2])
    assert abs(x[1] - w / 2) < 1e-6 and y[1] < h / 2   # north is up
    assert x[2] < w / 2                                 # east is left
    assert abs((h / 2 - y[1]) - 60.0) < 0.1             # 6 arcmin at 10 px/arcmin
    x, y = nebulae.sky_to_pixel([83.8], [-5.3], dict(place, north_deg=90.0), w, h)
    assert x[0] > w / 2 + 59.9 and abs(y[0] - h / 2) < 1e-6  # north now points right


def test_nebula_window():
    from sc_pipeline.enrich import nebulae
    assert nebulae.window(0.5, 0.5) == 1.0
    assert nebulae.window(0.5 + 0.37, 0.5) == 1.0      # inside r = 0.75
    assert nebulae.window(1.0, 0.5) == 0.0             # the ellipse touches the edge
    assert nebulae.window(0.0, 0.0) == 0.0             # the corners are gone
    assert 0.0 < nebulae.window(0.5, 0.06) < 1.0


def test_nebula_credit_tidy():
    from sc_pipeline.enrich import nebulae
    assert nebulae._tidy_credit("KPNO/NOIRLab/NSF/AURA\n Image Processing: T.A. Rector") == \
        "KPNO/NOIRLab/NSF/AURA; Image Processing: T.A. Rector"
    assert nebulae._tidy_credit("WIYN and NOIRLab/ NSF /AURA") == "WIYN and NOIRLab/NSF/AURA"



from sc_pipeline.enrich import gaia_stars  # noqa: E402


def _gaia(rows):
    return pd.DataFrame(rows, columns=gaia_stars.COLUMNS.split(","))


def test_gaia_distances_prefer_bailer_jones_then_parallax_then_estimate():
    t = _gaia([
        [1, 10.0, 0.0, 10.0, 50.0, 8.0, 1.0, 90.0, 100.0],      # photogeometric
        [2, 10.0, 0.0, 10.0, 50.0, 8.2, 1.0, 90.0, np.nan],     # geometric
        [3, 10.0, 0.0, 4.0, 10.0, 8.1, 1.0, np.nan, np.nan],    # 1 / parallax (good to 10 %)
        [4, 10.0, 0.0, 4.0, 2.0, 8.3, 1.0, np.nan, np.nan],     # nothing usable: estimated
    ])
    d, est = gaia_stars.distances(t)
    assert d[:3].tolist() == [100.0, 90.0, 250.0]
    assert est.tolist() == [False, False, False, True]
    assert np.isfinite(d[3]) and d[3] > 0


def test_gaia_catalogue_match_needs_position_and_magnitude():
    t = _gaia([
        [1, 10.0, 20.0, 1, 50, 6.0, 1.0, 10, 10],
        [2, 10.0, 20.001, 1, 50, 9.5, 1.0, 10, 10],   # 3.6" away
    ])
    m = gaia_stars.catalogue_matches(t, [10.0, 10.0, 50.0], [20.001, 20.0, 0.0], [9.4, 9.4, 5.0])
    assert m.tolist() == [1, 1, -1]   # at (10, 20) the exact match is 3.4 mag off: the source 3.6" away wins


def test_gaia_records_sorted_and_v_from_g():
    t = _gaia([
        [1, 0.0, 0.0, 1, 50, 10.0, 0.0, 10.0, 10.0],
        [2, 0.0, 0.0, 1, 50, 5.0, 0.0, 10.0, 10.0],
    ])
    rec = gaia_stars.make_records(t)
    assert rec["abs_mag"][0] < rec["abs_mag"][1]
    # At 10 pc the absolute magnitude is V; for BP-RP = 0, G - V = -0.027.
    assert abs(rec["abs_mag"][0] - (5.0 + 0.02704)) < 1e-5


def test_galaxy_card_replaces_its_dome_light():
    from sc_pipeline.enrich import sky
    bins = 5
    H, W = 180 * bins, 360 * bins
    place = {"ra": 80.9, "dec": -69.8, "width_arcmin": 14 * 60.0, "height_arcmin": 14 * 60.0, "north_deg": 0.0}
    img = np.zeros((H, W, 4), np.float32)
    img[..., :3] = 0.1                                       # the Milky Way's level
    rows, cols, win, radius = sky.card_grid(place, H, W)
    bump = radius < 0.4                                      # well inside the window (win = 1)
    sub = img[np.ix_(rows, cols)]
    sub[bump, :3] += 1.0
    img[np.ix_(rows, cols)] = sub
    b_edges = np.radians(np.linspace(-90.0, 90.0, H + 1))
    omega = (np.radians(1.0 / bins) * np.diff(np.sin(b_edges)) * (180 / np.pi * 3600) ** 2)[rows]
    expect = float((bump * omega[:, None]).sum()) * 10 ** (-0.4 * sky.MAG_ZERO)
    assert abs(sky.galaxy_excess(img, place, bins) / expect - 1) < 1e-3
    nebs = pd.DataFrame([{"ra_deg": 80.9, "dec_deg": -69.8, "width_arcmin": 840.0, "height_arcmin": 840.0,
                          "north_deg": 0.0, "galaxy": 1, "texture": "neb_lmc.png"}])
    assert sky.flatten_galaxies(img, nebs) == 1
    assert np.allclose(img[np.ix_(rows, cols)][..., :3], 0.1, atol=1e-5)


def test_star_tree_keeps_every_star_and_its_light(tmp_path, monkeypatch):
    from sc_pipeline.enrich import dr4_tree as t
    monkeypatch.setattr(t, "NODE_CAPACITY", 100)
    monkeypatch.setattr(t, "MEMORY_LIMIT", 3000)
    monkeypatch.setattr(t, "STREAM_BLOCK", 1000)
    monkeypatch.setattr(t.net, "raw_dir", lambda s: tmp_path / s)
    rng = np.random.default_rng(3)
    n = 10_000
    rec = np.zeros(n, t.STAGE1)
    for ax in "xyz":
        rec[ax] = rng.normal(0, 500, n)
    rec["m"] = rng.uniform(-5, 15, n)
    rec["c"] = rng.integers(0, 256, n)
    parts = [tmp_path / f"s{k}.npy" for k in range(3)]
    for k, p in enumerate(parts):
        np.save(p, rec[k::3])
    (tmp_path / "build").mkdir()
    stats = t.build_tree(tmp_path / "build", parts)
    assert stats["stars"] == n
    head = (tmp_path / "build" / "star_tree" / "nodes.bin").read_bytes()
    nodes = np.frombuffer(head[t.HEADER:], t.NODE)
    pts = np.fromfile(tmp_path / "build" / "star_tree" / "points.bin", t.POINT)
    assert nodes["count"].sum() == n == len(pts)
    root = nodes[0]
    L = 10 ** (-0.4 * rec["m"].astype(np.float64))
    assert abs(root["all_lum"] / L.sum() - 1) < 1e-4
    # Brightest first: every node's own stars are at least as bright as anything below it.
    inner = nodes[(nodes["child"] >= 0).any(axis=1)]
    assert (inner["m_faint"] <= inner["m_bright_below"] + 1e-6).all()
    # Within a node, brightest first.
    for nd in nodes:
        assert (np.diff(pts[nd["first"]:nd["first"] + nd["count"]]["m"].astype(int)) >= 0).all()
    # Points decode back inside their node's cube.
    for nd in nodes[:20]:
        p = pts[nd["first"]:nd["first"] + nd["count"]]
        x = nd["center"][0] - nd["half"] + (p["x"] + 0.5) / 65536 * 2 * nd["half"]
        assert (np.abs(x - nd["center"][0]) <= nd["half"]).all()
    # Light grids: each node's cells hold its whole subtree's light (fractions summing to 1).
    t.build_grids(tmp_path / "build" / "star_tree")
    raw = (tmp_path / "build" / "star_tree" / "light.bin").read_bytes()
    count = np.frombuffer(raw, "<u4", 1, 8)[0]
    index = np.frombuffer(raw, np.dtype([("first", "<u4"), ("count", "<u4")]), count, t.LIGHT_HEADER)
    cells = np.frombuffer(raw, t.LIGHT_CELL, offset=t.LIGHT_HEADER + index.nbytes)
    for i in range(len(nodes)):
        c = cells[index["first"][i]:index["first"][i] + index["count"][i]]
        assert abs(c["lum"].astype(np.float64).sum() - 1) < 0.02
        assert (c["cell"] < t.GRID ** 3).all()


def test_dr4_distances_follow_the_rules():
    from sc_pipeline.enrich import dr4_distance as dd
    # A prior whose every cell holds distances 100..10,000 pc.
    sample = pd.DataFrame({"hpx": np.repeat(np.arange(12 * 4 ** dd.PRIOR_LEVEL), 50) % (12 * 4 ** dd.PRIOR_LEVEL),
                           "gbin": 5, "dist": np.tile(np.geomspace(100, 10_000, 50), 12 * 4 ** dd.PRIOR_LEVEL)})
    prior = dd.Prior(sample)
    sid = np.array([2 ** 35 * 1000, 2 ** 35 * 2000, 2 ** 35 * 3000, 2 ** 35 * 4000], np.int64)
    t = pd.DataFrame({"source_id": sid, "ra": [10.0, 10.0, 10.0, 80.9], "dec": [40.0, 40.0, 40.0, -69.8],
                      "parallax": [10.0, 0.5, 1.0, 0.02], "parallax_error": [0.1, 1.0, 0.3, 0.2],
                      "pmra": [0, 0, 0, 1.85], "pmdec": [0, 0, 0, 0.3],
                      "phot_g_mean_mag": [15.0, 17.5, 17.5, 19.0], "distance_gspphot": [np.nan, 2500.0, np.nan, 900.0]})
    d, how = dd.distances(t, prior)
    assert list(how) == [dd.BY_PARALLAX, dd.BY_GSPPHOT, dd.BY_PRIOR, dd.BY_CLOUD]
    assert abs(d[0] - 100.0) < 1e-6 and d[1] == 2500.0
    assert 600 < d[2] < 1700          # parallax 1.0 +- 0.3 picks prior samples near 1 kpc
    assert 40_000 < d[3] < 60_000     # in the LMC


def test_nebula_pixel_to_sky_inverts():
    from sc_pipeline.enrich import nebulae
    place = {"ra": 83.8, "dec": -5.4, "width_arcmin": 600.0, "height_arcmin": 400.0, "north_deg": 23.0}
    ra, dec = [83.1, 84.5, 83.8], [-6.9, -4.2, -5.4]
    x, y = nebulae.sky_to_pixel(ra, dec, place, 1500, 1000)
    r2, d2 = nebulae.pixel_to_sky(x, y, place, 1500, 1000)
    assert abs(r2 - ra).max() < 1e-7 and abs(d2 - dec).max() < 1e-7


def test_nebula_window_on_itself_and_far():
    from sc_pipeline.enrich import nebulae
    place = {"ra": 10.0, "dec": 40.0, "width_arcmin": 120.0, "height_arcmin": 120.0, "north_deg": 0.0}
    w = nebulae.window_on(place, place, 200, 200)
    assert w[100, 100] > 0.99 and w[0, 0] < 0.01
    far = dict(place, ra=100.0)
    assert not nebulae.overlaps(place, far) and nebulae.window_on(far, place, 64, 64).max() == 0.0


def test_read_fits_image():
    import struct
    from sc_pipeline.enrich import nebulae
    cards = ["SIMPLE  =                    T", "BITPIX  =                  -32", "NAXIS   =                    2",
             "NAXIS1  =                    3", "NAXIS2  =                    2", "BZERO   =                  1.0", "END"]
    head = "".join(c.ljust(80) for c in cards).ljust(2880).encode()
    data = struct.pack(">6f", 0, 1, 2, 3, 4, float("nan")).ljust(2880, b"\0")
    a = nebulae.read_fits_image(head + data)
    assert a.shape == (2, 3) and a[0, 1] == 2.0 and a[1, 0] == 4.0 and np.isnan(a[1, 2])
