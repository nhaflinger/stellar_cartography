"""Phase shifting: sub-pixel projector positions from sinusoidal stripes.

The Gray codes give each camera pixel a whole projector column and row. Phase shifting refines them:
the projector shows a sinusoid across its columns (then rows), period P pixels, in N steps each
shifted by 1/N of a period. A camera pixel sees I_k = A + B cos(phi - 2 pi k / N), with A and B
whatever the surface and room make of them; the sums S = sum I_k sin(2 pi k / N) and
C = sum I_k cos(2 pi k / N) give phi = atan2(S, C), the position within the period, independently of
A and B. The Gray code says which period it is (unwrapping): it only has to be right to within half
a period, which it is by a wide margin.

The position is read at each camera pixel on its own, rather than averaged over neighbours as
refine does, so it holds up to the edges of objects. With N steps, a projector's gamma (its
nonlinear response) only distorts harmonics that the sums cancel up to order N - 2, so N = 8 is
indifferent to it.

The frames are named <axis>_p<period>_<k> (col_p16_0 ... col_p16_7, row_p16_0 ...), so the
sequence describes itself.
"""

from __future__ import annotations

import re

import numpy as np

from . import graycode
from .refine import refine

STEPS = 8
PERIOD = 16

_NAME = re.compile(r"^(col|row)_p(\d+)_(\d+)$")


def names(steps: int = STEPS, period: int = PERIOD) -> list[str]:
    return [f"{axis}_p{period}_{k}" for axis in ("col", "row") for k in range(steps)]


def patterns(width: int, height: int, steps: int = STEPS, period: int = PERIOD) -> dict[str, np.ndarray]:
    """The phase-shifted frames, as 8-bit projector images (height x width); a pixel's phase is taken
    at its centre (pixel x is at x, as OpenCV has it)."""
    out = {}
    for axis, n in (("col", width), ("row", height)):
        x = np.arange(n)
        for k in range(steps):
            v = np.round(127.5 + 127.5 * np.cos(2 * np.pi * (x / period - k / steps))).astype(np.uint8)
            img = np.broadcast_to(v[None, :], (height, width)) if axis == "col" else np.broadcast_to(v[:, None], (height, width))
            out[f"{axis}_p{period}_{k}"] = np.ascontiguousarray(img)
    return out


def _sequence(frames: dict[str, np.ndarray], axis: str) -> tuple[int, list[np.ndarray]] | None:
    found = {}
    for name in frames:
        m = _NAME.match(name)
        if m and m.group(1) == axis:
            found[int(m.group(3))] = (int(m.group(2)), frames[name])
    if not found:
        return None
    steps = len(found)
    period = found[0][0]
    if sorted(found) != list(range(steps)) or steps < 3:
        raise ValueError(f"incomplete phase-shift sequence for {axis}: steps {sorted(found)}")
    return period, [found[k][1] for k in range(steps)]


def unwrap(phi: np.ndarray, period: int, coarse: np.ndarray) -> np.ndarray:
    """Positions (projector pixels) from the phase phi (radians) and a coarse position (the Gray
    code's): the one of phi's positions, a period apart, nearest the coarse one."""
    p = np.mod(phi, 2 * np.pi) / (2 * np.pi) * period
    return p + np.round((coarse - p) / period) * period


def decode_axis(images: list[np.ndarray], period: int, coarse: np.ndarray,
                contrast: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """(position, modulation) for one axis: the sub-pixel positions and the sinusoid's amplitude B."""
    n = len(images)
    d = 2 * np.pi * np.arange(n) / n
    S = np.zeros(images[0].shape, np.float32)
    C = np.zeros_like(S)
    for img, dk in zip(images, d):
        f = img.astype(np.float32)
        S += f * np.float32(np.sin(dk))
        C += f * np.float32(np.cos(dk))
    phi = np.arctan2(S, C)
    modulation = 2 / n * np.hypot(S, C)
    return unwrap(phi, period, coarse.astype(np.float32)), modulation


def positions(frames: dict[str, np.ndarray], width: int, height: int, min_modulation: float = 0.15,
              max_jump: float = 0.25) -> tuple[np.ndarray, np.ndarray, np.ndarray, str]:
    """Each camera pixel's sub-pixel projector column and row (float, NaN where unknown), whether it
    has them, and which method gave them ("phase" or "gray"). With phase-shift frames in the sequence
    they come from those: kept where the sinusoid's amplitude is at least min_modulation of the white
    minus black contrast (it would be half of it, unblurred), and where they lie within max_jump
    periods of the Gray code (otherwise one of the two misread; the Gray code is only good to about
    a camera pixel's width, several projector pixels when the projector has more pixels than the camera
    sees, and unwrapping needs it to within half a period). Without, from the Gray codes refined
    over a window (refine)."""
    col, row, valid = graycode.decode(frames, width, height)
    cs, rs = _sequence(frames, "col"), _sequence(frames, "row")
    if cs is None or rs is None:
        colf, rowf = refine(col, valid), refine(row, valid)
        ok = valid & np.isfinite(colf) & np.isfinite(rowf)
        return colf, rowf, ok, "gray"
    contrast = frames[graycode.WHITE].astype(np.float32) - frames[graycode.BLACK].astype(np.float32)
    out = []
    for (period, images), code in ((cs, col), (rs, row)):
        pos, mod = decode_axis(images, period, code, contrast)
        valid &= (mod >= min_modulation * contrast) & (np.abs(pos - code) <= max_jump * period)
        out.append(pos)
    colf = np.where(valid, out[0], np.nan).astype(np.float32)
    rowf = np.where(valid, out[1], np.nan).astype(np.float32)
    return colf, rowf, valid, "phase"
