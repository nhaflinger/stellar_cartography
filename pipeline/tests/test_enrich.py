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
