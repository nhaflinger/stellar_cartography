"""A synthetic room for the simulator: flat rectangles (walls, floor, ceiling, furniture faces, the
calibration board), each with an albedo (diffuse reflectance) that may vary across it. Rays are cast
against all of them at once (numpy); the nearest hit wins."""

from __future__ import annotations

from dataclasses import dataclass
from typing import Callable

import cv2
import numpy as np

Albedo = Callable[[np.ndarray, np.ndarray], np.ndarray]  # (s, t) in 0..1 across the rectangle -> albedo


@dataclass
class Rect:
    origin: np.ndarray  # one corner
    u: np.ndarray       # edge from it (s runs 0..1 along it)
    v: np.ndarray       # the other edge (t)
    albedo: Albedo
    name: str = ""

    @property
    def normal(self) -> np.ndarray:
        n = np.cross(self.u, self.v)
        return n / np.linalg.norm(n)


def constant(a: float) -> Albedo:
    return lambda s, t: np.full(np.shape(s), a, np.float32)


def mottled(base: float, amount: float, seed: int, scale: float = 1.0) -> Albedo:
    """A gently varying surface (paint, plaster): a few low-frequency waves about base."""
    rng = np.random.default_rng(seed)
    waves = [(rng.uniform(1, 6) * scale, rng.uniform(1, 6) * scale, rng.uniform(0, 2 * np.pi), rng.uniform(0.3, 1))
             for _ in range(5)]
    norm = sum(w[3] for w in waves)

    def f(s, t):
        a = sum(w * np.sin(2 * np.pi * (fs * s + ft * t) + p) for fs, ft, p, w in waves) / norm
        return (base + amount * a).astype(np.float32)
    return f


def textured(image: np.ndarray, black: float, white: float) -> Albedo:
    """An image (8-bit grey, row 0 at t = 0) stretched over the rectangle: the calibration board."""
    img = image.astype(np.float32) / 255.0
    h, w = img.shape

    def f(s, t):
        v = sample(img, np.ravel(s) * w - 0.5, np.ravel(t) * h - 0.5, border=cv2.BORDER_REPLICATE)
        return (black + (white - black) * v.reshape(np.shape(s))).astype(np.float32)
    return f


def sample(img: np.ndarray, x: np.ndarray, y: np.ndarray, border=cv2.BORDER_CONSTANT) -> np.ndarray:
    """Bilinear lookups of img at pixel coordinates (x, y), any number of them (cv2.remap's maps
    are limited to 32767 a side, so they are laid out in rows of 4096)."""
    n = len(x)
    w = 4096
    rows = max(1, -(-n // w))
    mx = np.full(rows * w, -1e4, np.float32)
    my = np.full(rows * w, -1e4, np.float32)
    mx[:n], my[:n] = x, y
    out = cv2.remap(img, mx.reshape(rows, w), my.reshape(rows, w), cv2.INTER_LINEAR, borderMode=border, borderValue=0)
    return out.reshape(rows * w, *img.shape[2:])[:n]


def box(lo, hi, albedo: Albedo, name: str, inward: bool = False) -> list[Rect]:
    """An axis-aligned box's faces (all six; the floor face of furniture is never seen anyway)."""
    lo, hi = np.asarray(lo, float), np.asarray(hi, float)
    dx, dy, dz = np.diag(hi - lo)
    faces = [
        (lo, dy, dz, "x-"), (lo + dx, dz, dy, "x+"),
        (lo, dz, dx, "y-"), (lo + dy, dx, dz, "y+"),
        (lo, dx, dy, "z-"), (lo + dz, dy, dx, "z+"),
    ]
    out = []
    for o, u, v, tag in faces:
        if inward:
            u, v = v, u
        out.append(Rect(o, u, v, albedo, f"{name} {tag}"))
    return out


@dataclass
class Hits:
    t: np.ndarray       # distance along the ray (inf: no hit)
    index: np.ndarray   # which rectangle (-1: none)
    s: np.ndarray
    tt: np.ndarray


class Scene:
    def __init__(self, rects: list[Rect]):
        self.rects = rects

    def cast(self, origin: np.ndarray, dirs: np.ndarray) -> Hits:
        """Nearest hits of rays origin + d t (origin: 3 or N x 3; dirs: N x 3 unit)."""
        n = len(dirs)
        o = np.broadcast_to(np.asarray(origin, float), (n, 3))
        best = np.full(n, np.inf)
        idx = np.full(n, -1, np.int32)
        bs = np.zeros(n)
        bt = np.zeros(n)
        for k, r in enumerate(self.rects):
            nrm = r.normal
            denom = dirs @ nrm
            with np.errstate(divide="ignore", invalid="ignore"):
                t = ((r.origin - o) @ nrm) / denom
            ok = np.isfinite(t) & (t > 1e-9) & (t < best)
            if not ok.any():
                continue
            p = o[ok] + dirs[ok] * t[ok, None] - r.origin
            s = p @ r.u / (r.u @ r.u)
            tt = p @ r.v / (r.v @ r.v)
            inside = (s >= 0) & (s <= 1) & (tt >= 0) & (tt <= 1)
            sel = np.flatnonzero(ok)[inside]
            best[sel] = t[sel]
            idx[sel] = k
            bs[sel] = s[inside]
            bt[sel] = tt[inside]
        return Hits(best, idx, bs, bt)

    def albedo(self, hits: Hits) -> np.ndarray:
        a = np.zeros(len(hits.t), np.float32)
        for k, r in enumerate(self.rects):
            sel = hits.index == k
            if sel.any():
                a[sel] = r.albedo(hits.s[sel], hits.tt[sel])
        return a

    def normals(self, hits: Hits) -> np.ndarray:
        nrm = np.array([r.normal for r in self.rects] + [[0.0, 0.0, 0.0]])
        return nrm[hits.index]
