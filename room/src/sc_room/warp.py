"""Correcting the projection for a viewer: the projector image that, landing on the scanned room,
looks like the intended picture from the viewer's eye.

The intended picture is what a camera at the eye (the view) would see. For each projector pixel the
scan gives the 3D point its light lands on (projector_map); seen from the eye, that point lies in some
direction, and the view's pixel in that direction is what the projector pixel must show. This is the
engine's job later (on the GPU, every frame); here it is done once, in numpy, to check it.
"""

from __future__ import annotations

import cv2
import numpy as np

from .lens import Lens, Pose
from .scene import sample


def prewarp(projector_map: np.ndarray, view: Lens, eye: Pose, picture: np.ndarray,
            gain: np.ndarray | None = None) -> np.ndarray:
    """The projector image (Hp x Wp x C, as picture's dtype) for picture (H x W x C, the view's size).

    projector_map: per projector pixel, the 3D point its light lands on, in the camera's frame (NaN:
    unknown: gaps of a few pixels are filled, larger ones stay black). eye: the view's pose in the camera's frame.
    gain (Hp x Wp, optional): brightness_gain's, applied to the projector's light (taken as linear)."""
    hp, wp = projector_map.shape[:2]
    X = fill_gaps(projector_map).reshape(-1, 3).astype(np.float64)
    known = np.all(np.isfinite(X), axis=1)
    xe = eye.to_device(X[known])
    ahead = xe[:, 2] > 1e-3
    uv = np.full((len(xe), 2), -1e4)
    uv[ahead] = view.project(xe[ahead])
    img = picture.astype(np.float32)
    chans = img.shape[2] if img.ndim == 3 else 1
    out = np.zeros((hp * wp, chans), np.float32)
    vals = sample(img, uv[:, 0], uv[:, 1])
    out[known] = vals.reshape(len(vals), chans)
    if gain is not None:
        out *= np.nan_to_num(gain, nan=1.0).reshape(-1, 1)
    return np.clip(np.round(out), 0, 255).astype(picture.dtype).reshape(hp, wp, *picture.shape[2:])


def fill_gaps(projector_map: np.ndarray, iterations: int = 4) -> np.ndarray:
    """Fills pixels without a point (a few pixels wide at most) with the mean of their known 3 x 3
    neighbours, so they do not show as black specks; larger holes stay unknown."""
    m = np.all(np.isfinite(projector_map), axis=2).astype(np.float32)
    v = np.where(m[..., None] > 0, projector_map, 0).astype(np.float32)
    k = np.ones((3, 3), np.float32)
    for _ in range(iterations):
        s = cv2.filter2D(v, -1, k, borderType=cv2.BORDER_CONSTANT)
        c = cv2.filter2D(m, -1, k, borderType=cv2.BORDER_CONSTANT)
        grow = (m == 0) & (c >= 3)
        if not grow.any():
            break
        v[grow] = s[grow] / c[grow, None]
        m[grow] = 1
    return np.where(m[..., None] > 0, v, np.nan)


def brightness_gain(response: np.ndarray, strength: float = 1.0, percentile: float = 10.0) -> np.ndarray:
    """Per projector pixel, the factor (0..1) that evens out how bright its light looks where it lands
    (the scan's projector_response): surfaces that catch the light at a shallow angle, lie farther, or
    are darker look dimmer, so the rest is dimmed to match. A projector can only dim, so everything is
    brought down to the response at percentile (of the pixels where it is known); the few below it
    stay a little dim rather than darken the whole picture. On the simulated room the default (10th
    percentile) keeps 61 % of the light; the 25th keeps 78 %, leaving its dimmest quarter (mostly the
    ceiling, lit at a shallow angle) a little dim. In a dark room the eye adapts to the dimmer
    picture within seconds, so evenness costs less than the numbers suggest.

    strength (0..1) is how much of the difference is taken out: the gain is (target / response) **
    strength (0.5 halves the unevenness in ratio terms, which is how the eye judges brightness).

    It assumes the projector's light is linear in the frame's values; a real projector's response
    (its gamma) is to be measured and applied around this."""
    known = np.isfinite(response) & (response > 0)
    target = np.percentile(response[known], percentile)
    gain = np.ones_like(response, dtype=np.float32)
    gain[known] = np.minimum(target / response[known], 1.0) ** strength
    return gain
