"""End to end on a small synthetic rig: simulate, calibrate, scan, compare with the truth."""

import numpy as np

from sc_room import calibrate as cal
from sc_room import evaluate as ev
from sc_room import reconstruct as rc
from sc_room import simulate as sim


def test_scan_recovers_the_room(tmp_path):
    setup = sim.default_setup(camera_size=(1280, 720), projector_size=(640, 360))
    setup.optics.supersample = 1
    sim.simulate(tmp_path, setup, boards=12, log=lambda *a: None)
    c = cal.calibrate(tmp_path / "captures", log=lambda *a: None)
    s = rc.scan(cal.load_sequence(tmp_path / "captures" / "room"), c, log=lambda *a: None)
    out = tmp_path / "scan"
    out.mkdir()
    np.save(out / "camera_points.npy", s.camera_points)
    np.save(out / "projector_map.npy", s.projector_map)
    r = ev.evaluate(tmp_path, c, out)
    assert abs(r["pair"]["baseline_error_mm"]) < 3
    assert r["pair"]["rotation_error_deg"] < 0.5
    assert abs(r["projector"]["focal_error_pct"]) < 1
    # A 640-pixel projector is coarse: a pixel is about 6 cm of depth at 4 m.
    assert r["projector_map"]["coverage_pct"] > 80
    assert r["projector_map"]["median_relative_pct"] < 1.5
