"""Sub-pixel structured-light codes."""

from __future__ import annotations

import numpy as np


def refine(code: np.ndarray, valid: np.ndarray, radius: int = 2, agree: int = 3) -> np.ndarray:
    """Sub-pixel codes: the mean of the valid codes within radius (pixels) that lie within agree of
    the centre's (so a depth edge is not averaged across). NaN where invalid."""
    c = code.astype(np.float32)
    total = np.zeros_like(c)
    count = np.zeros_like(c)
    h, w = c.shape
    pad = np.pad(c, radius, constant_values=np.nan)
    pv = np.pad(valid, radius, constant_values=False)
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            n = pad[radius + dy:radius + dy + h, radius + dx:radius + dx + w]
            nv = pv[radius + dy:radius + dy + h, radius + dx:radius + dx + w]
            ok = nv & (np.abs(n - c) <= agree)
            total += np.where(ok, n, 0)
            count += ok
    return np.where(valid & (count > 0), total / np.maximum(count, 1), np.nan)
