"""Calibrating the camera-projector pair from views of the ChArUco board (Moreno & Taubin 2012,
"Simple, accurate, and robust projector-camera calibration").

For each pose of the board the rig captures the whole structured-light sequence. The camera finds
the board's corners in the all-white frame; the Gray codes say which projector pixel lit each camera
pixel, so a homography fitted to the decoded pixels around a corner (on the flat board) carries the
corner into the projector's image, to a fraction of a pixel. The projector is then calibrated as a
second camera that "saw" the same corners, and the pair's relative pose follows from stereo
calibration; a last joint refinement adjusts everything together.
"""

from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np

from . import graycode
from .board import Board
from .lens import Lens
from .refine import refine


def load_sequence(directory: Path) -> dict[str, np.ndarray]:
    frames = {}
    for p in sorted(Path(directory).glob("*.png")):
        frames[p.stem] = cv2.imread(str(p), cv2.IMREAD_GRAYSCALE)
    if graycode.WHITE not in frames:
        raise FileNotFoundError(f"no structured-light sequence in {directory}")
    return frames


def load_rig(captures: Path) -> tuple[int, int, Board]:
    rig = json.loads((Path(captures) / "rig.json").read_text())
    return int(rig["projector"]["width"]), int(rig["projector"]["height"]), Board.from_dict(rig["board"])


def projector_corners(ids: np.ndarray, pts: np.ndarray, col: np.ndarray, row: np.ndarray, valid: np.ndarray,
                      radius: float) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Carries board corners seen by the camera into the projector's image through local homographies
    (decoded pixels within radius of each corner). Returns the corners kept: ids, camera and projector
    positions."""
    h, w = valid.shape
    r = int(np.ceil(radius))
    keep, cam, proj = [], [], []
    for cid, (x, y) in zip(ids, pts):
        x0, x1 = max(0, int(x) - r), min(w, int(x) + r + 1)
        y0, y1 = max(0, int(y) - r), min(h, int(y) + r + 1)
        ys, xs = np.nonzero(valid[y0:y1, x0:x1])
        if len(xs) < 40:
            continue
        xs, ys = xs + x0, ys + y0
        near = (xs - x) ** 2 + (ys - y) ** 2 <= radius ** 2
        if near.sum() < 40:
            continue
        src = np.stack([xs[near], ys[near]], 1).astype(np.float64)
        dst = np.stack([col[ys[near], xs[near]], row[ys[near], xs[near]]], 1).astype(np.float64)
        H, inl = cv2.findHomography(src, dst, cv2.RANSAC, 1.5)
        if H is None or inl.sum() < 30:
            continue
        p = H @ np.array([x, y, 1.0])
        keep.append(cid)
        cam.append((x, y))
        proj.append(p[:2] / p[2])
    return np.array(keep, int), np.array(cam, float).reshape(-1, 2), np.array(proj, float).reshape(-1, 2)


@dataclass
class Calibration:
    camera: Lens
    projector: Lens
    R: np.ndarray   # X_projector = R @ X_camera + T (metres)
    T: np.ndarray
    rms: dict

    def to_dict(self) -> dict:
        return {"camera": self.camera.to_dict(), "projector": self.projector.to_dict(), "R": self.R.tolist(),
                "T": np.ravel(self.T).tolist(), "rms": self.rms}

    @staticmethod
    def from_dict(d: dict) -> "Calibration":
        return Calibration(Lens.from_dict(d["camera"]), Lens.from_dict(d["projector"]), np.array(d["R"], float),
                           np.array(d["T"], float), d.get("rms", {}))

    def save(self, path: Path) -> None:
        Path(path).write_text(json.dumps(self.to_dict(), indent=2))

    @staticmethod
    def load(path: Path) -> "Calibration":
        return Calibration.from_dict(json.loads(Path(path).read_text()))


def calibrate(captures: Path, log=print) -> Calibration:
    captures = Path(captures)
    pw, ph, board = load_rig(captures)
    corners3d = board.corners().astype(np.float32)
    obj, cam_pts, proj_pts = [], [], []
    size = None
    for d in sorted(captures.glob("board_*")):
        frames = load_sequence(d)
        white = frames[graycode.WHITE]
        size = (white.shape[1], white.shape[0])
        ids, pts = board.detect(white)
        if len(ids) < 12:
            log(f"{d.name}: board not found ({len(ids)} corners), skipped")
            continue
        col, row, valid = graycode.decode(frames, pw, ph)
        col, row = refine(col, valid), refine(row, valid)  # sub-pixel codes
        valid &= np.isfinite(col) & np.isfinite(row)
        # A corner's window: most of a square around it (the squares' size in the image, from the
        # spacing of neighbouring corners).
        spacing = np.median(np.sort(np.linalg.norm(pts[:, None] - pts[None], axis=2), axis=1)[:, 1])
        kid, kcam, kproj = projector_corners(ids, pts, col, row, valid, 0.9 * spacing)
        if len(kid) < 12:
            log(f"{d.name}: too few corners decoded ({len(kid)}), skipped")
            continue
        obj.append(corners3d[kid].reshape(-1, 1, 3))
        cam_pts.append(kcam.astype(np.float32).reshape(-1, 1, 2))
        proj_pts.append(kproj.astype(np.float32).reshape(-1, 1, 2))
        log(f"{d.name}: {len(kid)} corners")
    if len(obj) < 4:
        raise RuntimeError(f"only {len(obj)} usable board views (at least 4 needed, 10 or more advised)")

    flags = cv2.CALIB_FIX_K3
    rms_c, Kc, dc, _, _ = cv2.calibrateCamera(obj, cam_pts, size, None, None, flags=flags)
    rms_p, Kp, dp, _, _ = cv2.calibrateCamera(obj, proj_pts, (pw, ph), None, None, flags=flags)
    rms_s, Kc, dc, Kp, dp, R, T, _, _ = cv2.stereoCalibrate(
        obj, cam_pts, proj_pts, Kc, dc, Kp, dp, size, flags=cv2.CALIB_USE_INTRINSIC_GUESS | flags,
        criteria=(cv2.TERM_CRITERIA_COUNT | cv2.TERM_CRITERIA_EPS, 200, 1e-12))
    log(f"reprojection error (pixels): camera {rms_c:.3f}, projector {rms_p:.3f}, joint {rms_s:.3f}")
    return Calibration(Lens(size[0], size[1], Kc, np.ravel(dc)), Lens(pw, ph, Kp, np.ravel(dp)), R, np.ravel(T),
                       {"camera": rms_c, "projector": rms_p, "joint": rms_s, "views": len(obj)})
