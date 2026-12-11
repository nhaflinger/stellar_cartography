"""Lenses and poses: the pinhole-with-distortion model OpenCV calibrates, for the camera and the
projector alike (a projector is a camera with the light going the other way).

Device frames follow OpenCV: x right, y down, z forward (out of the lens). A pose maps the device
frame into the world: X_world = R @ X_device + t, so R's columns are the device's axes in the
world and t is the lens centre. Pixel coordinates are OpenCV's: pixel (i, j) has its centre at
(i, j) and spans i - 0.5 .. i + 0.5.
"""

from __future__ import annotations

from dataclasses import dataclass, field

import cv2
import numpy as np

_UNDISTORT_CRITERIA = (cv2.TERM_CRITERIA_COUNT | cv2.TERM_CRITERIA_EPS, 50, 1e-10)


@dataclass
class Lens:
    width: int
    height: int
    K: np.ndarray                                                # 3 x 3
    dist: np.ndarray = field(default_factory=lambda: np.zeros(5))  # k1 k2 p1 p2 k3

    @staticmethod
    def from_fov(width: int, height: int, hfov_deg: float, cx: float | None = None, cy: float | None = None,
                 dist=(0.0, 0.0, 0.0, 0.0, 0.0)) -> "Lens":
        f = 0.5 * width / np.tan(np.radians(hfov_deg) / 2)
        cx = (width - 1) / 2 if cx is None else cx
        cy = (height - 1) / 2 if cy is None else cy
        K = np.array([[f, 0, cx], [0, f, cy], [0, 0, 1]], float)
        return Lens(width, height, K, np.asarray(dist, float))

    def project(self, x_dev: np.ndarray) -> np.ndarray:
        """Device-frame points (N x 3, z > 0) to pixels (N x 2)."""
        px, _ = cv2.projectPoints(np.ascontiguousarray(x_dev, np.float64).reshape(-1, 1, 3), np.zeros(3), np.zeros(3),
                                  self.K, self.dist)
        return px.reshape(-1, 2)

    def normalized(self, px: np.ndarray) -> np.ndarray:
        """Pixels (N x 2) to undistorted normalized coordinates (N x 2): the ray is (x, y, 1)."""
        out = cv2.undistortPoints(np.ascontiguousarray(px, np.float64).reshape(-1, 1, 2), self.K, self.dist,
                                  criteria=_UNDISTORT_CRITERIA)
        return out.reshape(-1, 2)

    def rays(self, px: np.ndarray) -> np.ndarray:
        """Pixels (N x 2) to unit ray directions in the device frame (N x 3)."""
        n = self.normalized(px)
        d = np.concatenate([n, np.ones((len(n), 1))], axis=1)
        return d / np.linalg.norm(d, axis=1, keepdims=True)

    def pixel_grid(self, step: int = 1) -> np.ndarray:
        """Every step-th pixel centre, row-major, as (N x 2)."""
        ys, xs = np.mgrid[0:self.height:step, 0:self.width:step]
        return np.stack([xs.ravel(), ys.ravel()], axis=1).astype(np.float64)

    def to_dict(self) -> dict:
        return {"width": self.width, "height": self.height, "K": self.K.tolist(), "dist": np.ravel(self.dist).tolist()}

    @staticmethod
    def from_dict(d: dict) -> "Lens":
        return Lens(int(d["width"]), int(d["height"]), np.array(d["K"], float), np.array(d["dist"], float))


@dataclass
class Pose:
    R: np.ndarray  # device axes in the world (columns)
    t: np.ndarray  # lens centre in the world

    @staticmethod
    def look_at(eye, target, up=(0.0, 0.0, 1.0)) -> "Pose":
        eye, target, up = (np.asarray(v, float) for v in (eye, target, up))
        f = target - eye
        f /= np.linalg.norm(f)
        r = np.cross(f, up)
        r /= np.linalg.norm(r)
        d = np.cross(f, r)
        return Pose(np.stack([r, d, f], axis=1), eye)

    def to_device(self, x_world: np.ndarray) -> np.ndarray:
        return (np.asarray(x_world) - self.t) @ self.R

    def to_world(self, x_dev: np.ndarray) -> np.ndarray:
        return np.asarray(x_dev) @ self.R.T + self.t

    def compose(self, local: "Pose") -> "Pose":
        """A pose given in this one's device frame, in the world."""
        return Pose(self.R @ local.R, self.R @ local.t + self.t)

    def to_dict(self) -> dict:
        return {"R": self.R.tolist(), "t": self.t.tolist()}

    @staticmethod
    def from_dict(d: dict) -> "Pose":
        return Pose(np.array(d["R"], float), np.array(d["t"], float))


def rotation(axis, deg: float) -> np.ndarray:
    """Rotation matrix about a unit axis."""
    rvec = np.asarray(axis, float) / np.linalg.norm(axis) * np.radians(deg)
    return cv2.Rodrigues(rvec)[0]


def relative(camera: Pose, projector: Pose) -> tuple[np.ndarray, np.ndarray]:
    """The projector in the camera's frame, as OpenCV's stereo calibration gives it:
    X_projector = R @ X_camera + T."""
    R = projector.R.T @ camera.R
    T = projector.R.T @ (camera.t - projector.t)
    return R, T
