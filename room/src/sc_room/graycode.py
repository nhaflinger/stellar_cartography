"""Gray-code structured light: the patterns the projector shows, and decoding the camera's pictures of
them into a map from camera pixels to projector pixels.

Each projector column (and row) gets its index in a binary-reflected Gray code, shown one bit at a
time, most significant first, each bit as a pattern and its inverse: a camera pixel's bit is whether
it saw the pattern brighter than the inverse, which holds whatever the surface's colour and the room's
light. An all-white and an all-black frame show where the projector reaches at all.
"""

from __future__ import annotations

import math

import numpy as np

WHITE, BLACK = "white", "black"


def bit_count(n: int) -> int:
    return max(1, math.ceil(math.log2(n)))


def names(width: int, height: int) -> list[str]:
    """The sequence's frame names, in the order shown."""
    out = [WHITE, BLACK]
    for axis, n in (("col", width), ("row", height)):
        for k in range(bit_count(n)):
            out += [f"{axis}{k:02d}", f"{axis}{k:02d}i"]
    return out


def patterns(width: int, height: int) -> dict[str, np.ndarray]:
    """Every frame of the sequence, as 8-bit projector images (height x width)."""
    out = {WHITE: np.full((height, width), 255, np.uint8), BLACK: np.zeros((height, width), np.uint8)}
    for axis, n in (("col", width), ("row", height)):
        nb = bit_count(n)
        idx = np.arange(n)
        gray = idx ^ (idx >> 1)
        for k in range(nb):
            bit = ((gray >> (nb - 1 - k)) & 1).astype(np.uint8) * 255
            img = np.broadcast_to(bit[None, :], (height, width)) if axis == "col" else np.broadcast_to(bit[:, None], (height, width))
            out[f"{axis}{k:02d}"] = np.ascontiguousarray(img)
            out[f"{axis}{k:02d}i"] = np.ascontiguousarray(255 - img)
    return out


def gray_to_binary(g: np.ndarray) -> np.ndarray:
    b = g.copy()
    shift = g >> 1
    while shift.any():
        b ^= shift
        shift >>= 1
    return b


def decode(frames: dict[str, np.ndarray], width: int, height: int, min_contrast: float = 12.0,
           min_bit: float = 0.12, reliable_bits: int = 3) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Camera frames (8-bit, any size) to (col, row, valid): each camera pixel's projector column and
    row (integers, -1 where invalid) and whether it decoded.

    A pixel is kept where white minus black is at least min_contrast (grey levels), and where every
    bit but the finest reliable_bits differs from its inverse by min_bit of that contrast (the finest
    bits are often blurred to grey on a stripe edge: their sign is still the best guess)."""
    white = frames[WHITE].astype(np.float32)
    black = frames[BLACK].astype(np.float32)
    contrast = white - black
    valid = contrast >= min_contrast
    result = []
    for axis, n in (("col", width), ("row", height)):
        nb = bit_count(n)
        code = np.zeros(white.shape, np.int32)
        for k in range(nb):
            d = frames[f"{axis}{k:02d}"].astype(np.float32) - frames[f"{axis}{k:02d}i"].astype(np.float32)
            code = (code << 1) | (d > 0)
            if k < nb - reliable_bits:
                valid &= np.abs(d) >= min_bit * contrast
        value = gray_to_binary(code)
        valid &= value < n
        result.append(value)
    col, row = result
    col = np.where(valid, col, -1)
    row = np.where(valid, row, -1)
    return col, row, valid
