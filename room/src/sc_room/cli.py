"""sc-room: scan a room with one projector and one camera.

  sc-room simulate RUN     synthetic captures (RUN/captures) and their truth (RUN/truth)
  sc-room calibrate RUN    the camera-projector pair from the board views -> RUN/scan/calibration.json
  sc-room scan RUN         the room's shape and brightness -> RUN/scan/{camera_points,projector_map,projector_response}.npy, room.ply
  sc-room evaluate RUN     compares the calibration and scan with RUN/truth
  sc-room preview RUN      a viewer's view of a test card, projected as it is and corrected (RUN/preview)
  sc-room demo RUN         simulate, calibrate, scan, evaluate and preview
"""

from __future__ import annotations

import argparse
import json
import time
from pathlib import Path

import numpy as np

from . import calibrate as cal
from . import evaluate as ev
from . import preview as pv
from . import reconstruct as rc
from . import simulate as sim


def _size(s: str) -> tuple[int, int]:
    w, h = s.lower().split("x")
    return int(w), int(h)


def cmd_simulate(a) -> None:
    setup = sim.default_setup(camera_size=_size(a.camera), projector_size=_size(a.projector), seed=a.seed)
    t = time.time()
    sim.simulate(a.run, setup, boards=a.boards, seed=a.seed)
    print(f"simulated in {time.time() - t:.0f} s -> {a.run}")


def cmd_calibrate(a) -> None:
    c = cal.calibrate(Path(a.run) / "captures")
    out = Path(a.run) / "scan"
    out.mkdir(parents=True, exist_ok=True)
    c.save(out / "calibration.json")
    print(f"-> {out / 'calibration.json'}")


def cmd_scan(a) -> None:
    out = Path(a.run) / "scan"
    c = cal.Calibration.load(out / "calibration.json")
    s = rc.scan(cal.load_sequence(Path(a.run) / "captures" / "room"), c)
    np.save(out / "camera_points.npy", s.camera_points)
    np.save(out / "projector_map.npy", s.projector_map)
    np.save(out / "projector_response.npy", s.projector_response)
    (out / "scan.json").write_text(json.dumps(s.stats, indent=2))
    rc.write_ply(out / "room.ply", s.projector_map)
    print(f"-> {out}")


def cmd_evaluate(a) -> None:
    out = Path(a.run) / "scan"
    r = ev.evaluate(a.run, cal.Calibration.load(out / "calibration.json"), out)
    (out / "evaluation.json").write_text(json.dumps(r, indent=2))
    print(ev.report(r))


def cmd_preview(a) -> None:
    pv.preview(a.run)


def main(argv=None) -> None:
    p = argparse.ArgumentParser(prog="sc-room", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    for name in ("simulate", "calibrate", "scan", "evaluate", "preview", "demo"):
        s = sub.add_parser(name)
        s.add_argument("run", type=Path, nargs="?", default=Path("../data/room/synthetic"))
        if name in ("simulate", "demo"):
            s.add_argument("--camera", default="1920x1080", help="camera resolution (default 1920x1080)")
            s.add_argument("--projector", default="1920x1080", help="projector resolution (default 1920x1080)")
            s.add_argument("--boards", type=int, default=20, help="board poses (default 20)")
            s.add_argument("--seed", type=int, default=0)
    a = p.parse_args(argv)
    steps = {"simulate": [cmd_simulate], "calibrate": [cmd_calibrate], "scan": [cmd_scan], "evaluate": [cmd_evaluate],
             "preview": [cmd_preview], "demo": [cmd_simulate, cmd_calibrate, cmd_scan, cmd_evaluate, cmd_preview]}[a.cmd]
    for step in steps:
        step(a)


if __name__ == "__main__":
    main()
