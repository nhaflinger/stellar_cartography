"""How close a calibration and scan came to the simulator's truth."""

from __future__ import annotations

import json
from pathlib import Path

import cv2
import numpy as np

from .calibrate import Calibration
from .lens import Lens


def _lens(est: Lens, true: Lens, region: np.ndarray | None = None) -> dict:
    return {
        "focal_error_pct": float(100 * (est.K[0, 0] / true.K[0, 0] - 1)),
        "aspect_error_pct": float(100 * (est.K[1, 1] / est.K[0, 0] - true.K[1, 1] / true.K[0, 0])),
        "principal_point_error_px": float(np.hypot(est.K[0, 2] - true.K[0, 2], est.K[1, 2] - true.K[1, 2])),
        # The distortion's effect, rather than its coefficients (which trade off against each other):
        # the largest difference in where the two models put a pixel, over the image.
        "distortion_error_px": float(_max_mapping_difference(est, true, region)),
    }


def _max_mapping_difference(est: Lens, true: Lens, region: np.ndarray | None) -> float:
    """Over the image, or only the pixels of region (a mask) where given."""
    step = max(8, true.width // 80)
    px = true.pixel_grid(step=step)
    if region is not None:
        px = px[region[::step, ::step].ravel()]
    n = true.normalized(px)
    pts = np.concatenate([n, np.ones((len(n), 1))], 1)
    return float(np.max(np.linalg.norm(est.project(pts) - true.project(pts), axis=1)))


def _errors(est: np.ndarray, true: np.ndarray, mask: np.ndarray) -> dict:
    e = np.linalg.norm(est[mask] - true[mask], axis=1) * 1000
    d = np.linalg.norm(true[mask], axis=1)
    if not len(e):
        return {"count": 0}
    return {"count": int(len(e)), "median_mm": float(np.median(e)), "p95_mm": float(np.percentile(e, 95)),
            "max_mm": float(e.max()), "median_relative_pct": float(np.median(e / 1000 / d) * 100)}


def evaluate(run: Path, calib: Calibration, scan_dir: Path) -> dict:
    run = Path(run)
    truth = json.loads((run / "truth" / "truth.json").read_text())
    tcam, tproj = Lens.from_dict(truth["camera"]), Lens.from_dict(truth["projector"])
    R_true, T_true = np.array(truth["R"]), np.array(truth["T"])
    dR = calib.R @ R_true.T
    angle = float(np.degrees(np.linalg.norm(cv2.Rodrigues(dR)[0])))
    lit = np.load(run / "truth" / "camera_lit.npy")
    out = {
        # The camera only matters where the projector's light falls: the boards were held there.
        "camera": _lens(calib.camera, tcam, lit),
        "projector": _lens(calib.projector, tproj),
        "pair": {"baseline_true_mm": float(np.linalg.norm(T_true) * 1000),
                 "baseline_error_mm": float((np.linalg.norm(calib.T) - np.linalg.norm(T_true)) * 1000),
                 "position_error_mm": float(np.linalg.norm(calib.T - T_true) * 1000),
                 "rotation_error_deg": angle},
        "rms_px": calib.rms,
    }
    cam_true = np.load(run / "truth" / "camera_points.npy")
    cam_est = np.load(Path(scan_dir) / "camera_points.npy")
    have = np.all(np.isfinite(cam_est), axis=2)
    both = have & np.all(np.isfinite(cam_true), axis=2)
    out["camera_points"] = _errors(cam_est, cam_true, both)
    out["camera_points"]["coverage_pct"] = float(100 * (have & lit).sum() / max(lit.sum(), 1))
    out["camera_points"]["outside_lit"] = int((have & ~lit).sum())
    p_true = np.load(run / "truth" / "projector_points.npy")
    p_est = np.load(Path(scan_dir) / "projector_map.npy")
    hp = np.all(np.isfinite(p_est), axis=2)
    ht = np.all(np.isfinite(p_true), axis=2)
    out["projector_map"] = _errors(p_est, p_true, hp & ht)
    out["projector_map"]["coverage_pct"] = float(100 * (hp & ht).sum() / max(ht.sum(), 1))
    return out


def report(r: dict) -> str:
    lines = []
    for name in ("camera", "projector"):
        l = r[name]
        lines.append(f"{name:9s}  focal {l['focal_error_pct']:+.3f} %   principal point off {l['principal_point_error_px']:.2f} px"
                     f"   distortion within {l['distortion_error_px']:.2f} px"
                     + ("  (where the projector reaches)" if name == "camera" else ""))
    p = r["pair"]
    lines.append(f"pair       baseline {p['baseline_true_mm']:.1f} mm, error {p['baseline_error_mm']:+.2f} mm; "
                 f"projector position off {p['position_error_mm']:.2f} mm, rotation off {p['rotation_error_deg']:.4f} deg")
    rms = r["rms_px"]
    lines.append(f"rms        camera {rms['camera']:.3f} px, projector {rms['projector']:.3f} px, joint {rms['joint']:.3f} px "
                 f"({rms['views']} board views)")
    for key, label in (("camera_points", "points"), ("projector_map", "proj. map")):
        e = r[key]
        if e.get("count"):
            lines.append(f"{label:9s}  {e['count']:,} compared, coverage {e['coverage_pct']:.1f} %: error median "
                         f"{e['median_mm']:.2f} mm ({e['median_relative_pct']:.3f} % of distance), 95 % within "
                         f"{e['p95_mm']:.2f} mm, max {e['max_mm']:.1f} mm")
    return "\n".join(lines)
