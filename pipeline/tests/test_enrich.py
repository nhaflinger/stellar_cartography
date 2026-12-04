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
