import numpy as np
import pytest

from sc_pipeline.color import teff_from_bv, teff_to_linear_rgb
from sc_pipeline.coords import icrs_to_galactic_lb, icrs_to_galactic_xyz
from sc_pipeline.export import RECORD_DTYPE, read_scst, write_scst


def test_galactic_centre_and_pole():
    l, b = icrs_to_galactic_lb(266.40499, -28.93617)  # Galactic centre (ICRS)
    assert abs(b) < 1e-3 and min(l, 360 - l) < 1e-3
    _, b = icrs_to_galactic_lb(192.85948, 27.12825)    # North Galactic Pole
    assert b == pytest.approx(90.0, abs=1e-3)


def test_xyz_axes():
    gc = icrs_to_galactic_xyz(266.40499, -28.93617, 10.0)
    np.testing.assert_allclose(gc, [10, 0, 0], atol=1e-3)


def test_sun_colour_temperature():
    assert teff_from_bv(0.65) == pytest.approx(5780, rel=0.02)


def test_rgb_hue_trend():
    red, sun, blue = teff_to_linear_rgb([3000, 5800, 20000])
    assert red[0] == 1.0 and red[2] < 0.2          # M dwarfs: red, little blue
    assert sun.min() > 0.75                         # Sun: near-white
    assert blue[2] == 1.0 and blue[0] < 0.9         # hot stars: blue-white


def test_scst_roundtrip(tmp_path):
    rec = np.zeros(3, dtype=RECORD_DTYPE)
    rec["x"] = [1, 2, 3]
    rec["abs_mag"] = [-1, 0, 1]
    rec["r"] = [255, 10, 0]
    write_scst(tmp_path / "t.scst", rec)
    assert (tmp_path / "t.scst").stat().st_size == 32 + 3 * 20
    np.testing.assert_array_equal(read_scst(tmp_path / "t.scst"), rec)


def test_radius_estimates():
    from sc_pipeline.physics import luminosity_lsun, radius_rsun
    t = np.array([5772.0, 9940.0, 4290.0])
    r = radius_rsun(luminosity_lsun([4.83, 1.42, -0.30], t), t)
    np.testing.assert_allclose(r, [1.0, 1.71, 25.4], rtol=0.08)  # Sun, Sirius A, Arcturus


def test_phys_roundtrip(tmp_path):
    from sc_pipeline.export import PHYS_DTYPE, read_phys, write_phys
    ph = np.zeros(2, dtype=PHYS_DTYPE)
    ph["teff_k"] = [5772, 3000]
    ph["radius_rsun"] = [1, 0.2]
    write_phys(tmp_path / "p.phys", ph)
    np.testing.assert_array_equal(read_phys(tmp_path / "p.phys"), ph)


def test_info_tsv(tmp_path):
    import pandas as pd
    from sc_pipeline.export import INFO_TSV_COLUMNS, write_info_tsv
    t = pd.DataFrame({"hip": pd.array([32349, None], dtype="Int64"), "hd": pd.array([None, 1], dtype="Int64"),
                      "proper_name": pd.array(["Sirius", None], dtype="string"),
                      "designation": pd.array(["α CMa", "HD 1"], dtype="string"),
                      "constellation": pd.array(["CMa", None], dtype="string"),
                      "spectral_type": pd.array(["A0m...", "K0\tIII"], dtype="string"),
                      "app_mag": [-1.44, 7.0], "ra_deg": [101.287, 0.0], "dec_deg": [-16.716, 0.0]})
    write_info_tsv(tmp_path / "i.tsv", t)
    lines = (tmp_path / "i.tsv").read_text(encoding="utf-8").splitlines()
    assert lines[0].split("\t") == INFO_TSV_COLUMNS
    assert lines[1].split("\t")[:4] == ["0", "32349", "", "Sirius"]
    assert lines[2].split("\t")[6] == "K0 III"
