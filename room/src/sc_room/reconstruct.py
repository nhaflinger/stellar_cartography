"""The room's shape from its structured-light scan: decode, triangulate, and resample onto the
projector's pixels.

Decoding gives each camera pixel a projector column and row to a fraction of a pixel: the Gray codes
say which pixel, the phase-shifted sinusoids where within it (phase.positions). Each camera pixel's ray
and its projector pixel's ray are then intersected (triangulated) in the camera's frame; points whose
rays miss each other by more than a pixel or two are dropped.

The result the projection needs is one 3D point per projector pixel (projector_map): where that
pixel's light lands, resampled from the camera's points.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

import cv2
import numpy as np

from . import graycode, phase
from .calibrate import Calibration


def triangulate(calib: Calibration, cam_px: np.ndarray, proj_px: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Points (camera frame, N x 3) where camera pixels' and projector pixels' rays meet, and the
    rays' miss distance projected into the projector (pixels)."""
    xc = calib.camera.normalized(cam_px)
    xp = calib.projector.normalized(proj_px)
    P1 = np.hstack([np.eye(3), np.zeros((3, 1))])
    P2 = np.hstack([calib.R, calib.T.reshape(3, 1)])
    Xh = cv2.triangulatePoints(P1, P2, xc.T, xp.T)
    X = (Xh[:3] / Xh[3]).T
    # How far the point's projection falls from the decoded projector position.
    Xp = X @ calib.R.T + calib.T
    back = calib.projector.project(Xp)
    err = np.linalg.norm(back - proj_px, axis=1)
    err[(X[:, 2] <= 0) | (Xp[:, 2] <= 0)] = np.inf
    return X, err


def local_median(values: np.ndarray, radius: int) -> np.ndarray:
    """The median of the finite values within radius (a square window), per pixel."""
    h, w = values.shape
    pad = np.pad(values, radius, constant_values=np.nan)
    stack = [pad[radius + dy:radius + dy + h, radius + dx:radius + dx + w]
             for dy in range(-radius, radius + 1) for dx in range(-radius, radius + 1)]
    with np.errstate(all="ignore"):
        import warnings
        with warnings.catch_warnings():
            warnings.simplefilter("ignore", RuntimeWarning)
            return np.nanmedian(np.stack(stack), axis=0)


def projector_map(X: np.ndarray, proj_px: np.ndarray, width: int, height: int, extra: np.ndarray | None = None,
                  sigma: float | None = None, min_weight: float = 0.25,
                  max_spread: float = 0.01) -> tuple[np.ndarray, np.ndarray | None, int]:
    """One point per projector pixel (height x width x 3, NaN where unknown), from points X seen at
    projector positions proj_px: a Gaussian-weighted mean of the points within a few pixels
    (normalized convolution). It fills the gaps between samples (a camera can sample the projector's
    pixels more sparsely than one each) and averages out the codes' noise. sigma (pixels) defaults to
    the samples' spacing (at least 2): a camera with fewer pixels than the projector leaves wider gaps.
    Pixels with less than min_weight of the weight a typical one gets, or whose neighbours spread in distance by more than max_spread of it (a depth edge:
    two surfaces would be blended), are left unknown. extra (N x k, optional): other values carried
    along the same way (the measured brightness). Returns the map, extra's map (height x width x k) and
    how many pixels had a sample."""
    pi = np.round(proj_px).astype(int)
    inside = (pi[:, 0] >= 0) & (pi[:, 0] < width) & (pi[:, 1] >= 0) & (pi[:, 1] < height)
    flat = pi[inside, 1] * width + pi[inside, 0]
    k = 0 if extra is None else extra.shape[1]
    acc = np.zeros((width * height, 5 + k))
    Xi = X[inside]
    cols = [Xi, np.ones(len(Xi)), np.sum(Xi ** 2, axis=1)] + ([extra[inside]] if k else [])
    np.add.at(acc, flat, np.column_stack(cols))
    acc = acc.reshape(height, width, 5 + k).astype(np.float32)
    hit = acc[..., 3] > 0
    direct = int(hit.sum())
    # The samples' spacing: the area they cover (in blocks of 16 x 16 pixels) over their number.
    b = 16
    hb = np.pad(hit, ((0, -height % b), (0, -width % b))).reshape(-(-height // b), b, -(-width // b), b).any(axis=(1, 3))
    spacing = float(np.sqrt(hb.sum() * b * b / max(direct, 1)))
    if sigma is None:
        sigma = max(2.0, 0.8 * spacing)
    min_weight = min_weight / max(spacing, 1.0) ** 2
    blur = np.dstack([cv2.GaussianBlur(np.ascontiguousarray(acc[..., c]), (0, 0), sigma) for c in range(5 + k)])
    w = blur[..., 3]
    mean = blur[..., :3] / np.maximum(w, 1e-12)[..., None]
    spread = np.sqrt(np.maximum(blur[..., 4] / np.maximum(w, 1e-12) - np.sum(mean ** 2, axis=2), 0))
    ok = (w > min_weight) & (spread < max_spread * np.linalg.norm(mean, axis=2))
    ex = None
    if k:
        ex = np.where(ok[..., None], blur[..., 5:] / np.maximum(w, 1e-12)[..., None], np.nan).astype(np.float32)
    return np.where(ok[..., None], mean, np.nan).astype(np.float32), ex, direct


@dataclass
class Scan:
    camera_points: np.ndarray     # H x W x 3, camera frame, NaN where none
    projector_map: np.ndarray     # Hp x Wp x 3, camera frame, NaN where none
    # Hp x Wp: how bright each projector pixel's light looks where it lands (the camera's white
    # minus black, grey levels): the surface's reflectance times the light reaching it. NaN: unknown.
    projector_response: np.ndarray
    stats: dict


def scan(frames: dict[str, np.ndarray], calib: Calibration, max_error: float = 1.5, log=print) -> Scan:
    P = calib.projector
    colf, rowf, ok, method = phase.positions(frames, P.width, P.height)
    ys, xs = np.nonzero(ok)
    cam_px = np.stack([xs, ys], 1).astype(np.float64)
    proj_px = np.stack([colf[ys, xs], rowf[ys, xs]], 1).astype(np.float64)
    X, err = triangulate(calib, cam_px, proj_px)
    good = err <= max_error
    h, w = ok.shape
    # Points far off their neighbours' depth (straddling a depth edge, or a misdecoded pixel) go.
    depth = np.full((h, w), np.nan, np.float32)
    depth[ys[good], xs[good]] = X[good, 2]
    med = local_median(depth, 3)
    good &= np.abs(X[:, 2] - med[ys, xs]) <= 0.01 * X[:, 2]
    cam_points = np.full((h, w, 3), np.nan, np.float32)
    cam_points[ys[good], xs[good]] = X[good]

    response = (frames[graycode.WHITE].astype(np.float32) - frames[graycode.BLACK].astype(np.float32))[ys, xs]
    pmap, presp, direct = projector_map(X[good], proj_px[good], P.width, P.height, extra=response[good, None])
    stats = {"camera_pixels_decoded": int(ok.sum()), "method": method, "camera_points": int(good.sum()),
             "rejected": int((~good).sum()), "projector_pixels_direct": int(direct),
             "projector_pixels": int(np.all(np.isfinite(pmap), axis=2).sum()),
             "median_ray_miss_px": float(np.median(err[good])) if good.any() else None}
    log(f"decoded {stats['camera_pixels_decoded']:,} camera pixels; {stats['camera_points']:,} points "
        f"({stats['rejected']:,} rejected); projector map {stats['projector_pixels']:,} of {P.width * P.height:,} "
        f"pixels ({stats['projector_pixels_direct']:,} hit directly)")
    return Scan(cam_points, pmap.astype(np.float32), presp[..., 0], stats)


def write_ply(path: Path, pmap: np.ndarray, step: int = 4, max_jump: float = 0.05) -> None:
    """The projector map as a mesh (every step-th pixel; no faces across depth jumps over max_jump
    of the distance), binary PLY, for viewing in any mesh viewer."""
    g = pmap[::step, ::step]
    h, w = g.shape[:2]
    ok = np.all(np.isfinite(g), axis=2)
    index = np.full((h, w), -1, np.int64)
    index[ok] = np.arange(ok.sum())
    verts = g[ok].astype(np.float32)
    faces = []
    d = np.linalg.norm(g, axis=2)
    for (a, b, c) in (((0, 0), (0, 1), (1, 0)), ((0, 1), (1, 1), (1, 0))):
        ia = index[a[0]:h - 1 + a[0], a[1]:w - 1 + a[1]]
        ib = index[b[0]:h - 1 + b[0], b[1]:w - 1 + b[1]]
        ic = index[c[0]:h - 1 + c[0], c[1]:w - 1 + c[1]]
        da = d[a[0]:h - 1 + a[0], a[1]:w - 1 + a[1]]
        db = d[b[0]:h - 1 + b[0], b[1]:w - 1 + b[1]]
        dc = d[c[0]:h - 1 + c[0], c[1]:w - 1 + c[1]]
        lo = np.fmin(np.fmin(da, db), dc)
        hi = np.fmax(np.fmax(da, db), dc)
        sel = (ia >= 0) & (ib >= 0) & (ic >= 0) & (hi - lo <= max_jump * lo)
        faces.append(np.stack([ia[sel], ib[sel], ic[sel]], 1))
    faces = np.concatenate(faces).astype(np.int32)
    header = (f"ply\nformat binary_little_endian 1.0\nelement vertex {len(verts)}\nproperty float x\n"
              f"property float y\nproperty float z\nelement face {len(faces)}\nproperty list uchar int vertex_indices\n"
              "end_header\n").encode()
    face_rec = np.zeros(len(faces), dtype=[("n", "u1"), ("i", "<i4", 3)])
    face_rec["n"] = 3
    face_rec["i"] = faces
    with open(path, "wb") as f:
        f.write(header)
        f.write(verts.astype("<f4").tobytes())
        f.write(face_rec.tobytes())
