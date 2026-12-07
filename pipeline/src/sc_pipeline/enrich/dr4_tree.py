"""The star tree: Gaia DR4's sources (G >= MAG_MIN) as a brightest-first octree, for streaming.

The engine cannot draw two billion points a frame. It walks this tree instead: each node holds the
brightest NODE_CAPACITY stars of its cube (by absolute magnitude) and hands the rest to its eight
children, so the stars a view can see are near the top, and a node whose stars would be too faint
to see from the eye is drawn as the summed light it stores (the glow of everything below it).

Build, in three passes:
  1. records:  per downloaded file (in parallel): distance (dr4_distance), V from G and BP-RP,
               absolute V (no extinction: as seen), Galactic position, colour code; written to
               data/raw/gaia_dr4/stage1/ (18 bytes a source);
  2. tree:     top-down from the root cube (Sun at the centre). A node with more sources than fit
               in memory is split on disk (two streaming passes: find its brightest, then write
               the rest to eight child files); below MEMORY_LIMIT it is built in memory;
  3. output:   star_tree/points.bin (8 bytes a star, node by node, brightest first) and
               star_tree/nodes.bin (the nodes, with each one's own and subtree's summed light,
               colour and centroid);
  4. grids:    star_tree/light.bin: each node's subtree light in 8^3 cells of its cube, so a node
               the engine does not open can be drawn as many small blobs rather than one.

Spec in docs/data-format.md.
"""

import json
import math
import os
import shutil
import struct
import time
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

import numpy as np
import pandas as pd
import pyarrow.parquet as pq

from .. import color
from ..coords import icrs_to_galactic_xyz
from . import dr4, dr4_distance, net, sky

MAG_MIN = 12.0                 # brighter stars: the catalogue and the G < 12 Gaia layer
ROOT_HALF = 131072.0           # pc: the root cube is +-2^17 pc around the Sun
NODE_CAPACITY = 32768
MEMORY_LIMIT = 120_000_000     # sources: larger nodes are split on disk
MAX_DEPTH = 24
STREAM_BLOCK = 8_000_000
WORKERS = 8

STAGE1 = np.dtype([("x", "<f4"), ("y", "<f4"), ("z", "<f4"), ("m", "<f4"), ("c", "u1"), ("how", "u1")])
POINT = np.dtype([("x", "<u2"), ("y", "<u2"), ("z", "<u2"), ("m", "u1"), ("c", "u1")])
AGG = [("lum", "<f4"), ("r", "<f4"), ("g", "<f4"), ("b", "<f4"), ("cx", "<f4"), ("cy", "<f4"), ("cz", "<f4"),
       ("rad", "<f4")]
NODE = np.dtype([("center", "<f8", 3), ("half", "<f8"), ("first", "<u8"), ("count", "<u4"), ("depth", "u1"),
                 ("pad", "u1", 3), ("child", "<i4", 8), ("m_bright", "<f4"), ("m_faint", "<f4"),
                 ("m_bright_below", "<f4")]
                + [("own_" + n, t) for n, t in AGG] + [("all_" + n, t) for n, t in AGG] + [("pad2", "u1", 4)])
MAGIC, VERSION, HEADER = b"SCTR", 1, 8192
M_ZERO, M_STEP = -10.0, 0.125  # absolute V = M_ZERO + code * M_STEP
C_SCALE, C_ZERO = 51.0, -0.5   # BP-RP = C_ZERO + code / C_SCALE; code 255: unknown


def colour_lut() -> np.ndarray:
    """(256, 3) linear RGB (brightest channel 1) per colour code."""
    bp = C_ZERO + np.arange(256) / C_SCALE
    bp[255] = 1.0
    return color.teff_to_linear_rgb(sky.teff_from_bp_rp(bp)).astype(np.float32)


# ---- pass 1: records ------------------------------------------------------------------------

_PRIOR: dr4_distance.Prior | None = None


def _init_worker(prior_path: str) -> None:
    global _PRIOR
    z = np.load(prior_path)
    p = dr4_distance.Prior.__new__(dr4_distance.Prior)
    p.density, p.counts, p.n_bins = z["density"], z["counts"], int(z["n_bins"])
    _PRIOR = p


def _stage1_path(src: Path) -> Path:
    return net.raw_dir("gaia_dr4") / "stage1" / (src.stem + ".npy")


def records_for(src: Path) -> dict:
    out = _stage1_path(src)
    t = pq.read_table(src).to_pandas()
    n_all = len(t)
    t = t[t["phot_g_mean_mag"] >= MAG_MIN].reset_index(drop=True)
    d, how = dr4_distance.distances(t, _PRIOR)
    ok = np.isfinite(d) & (d > 0)
    t, d, how = t[ok].reset_index(drop=True), d[ok], how[ok]
    bprp = t["bp_rp"].to_numpy(np.float64)
    known = np.isfinite(bprp)
    v = t["phot_g_mean_mag"].to_numpy(np.float64) - sky.g_minus_v(np.clip(np.where(known, bprp, 1.0), -0.5, 5.0))
    xyz = icrs_to_galactic_xyz(t["ra"].to_numpy(np.float64), t["dec"].to_numpy(np.float64), d)
    inside = (np.abs(xyz) < ROOT_HALF).all(axis=1)
    rec = np.zeros(int(inside.sum()), STAGE1)
    rec["x"], rec["y"], rec["z"] = xyz[inside, 0], xyz[inside, 1], xyz[inside, 2]
    rec["m"] = (v - 5.0 * np.log10(d) + 5.0)[inside]
    rec["c"] = np.where(known, np.clip(np.round((bprp - C_ZERO) * C_SCALE), 0, 254), 255)[inside]
    rec["how"] = how[inside]
    out.parent.mkdir(parents=True, exist_ok=True)
    np.save(out.with_suffix(".part.npy"), rec)
    os.replace(out.with_suffix(".part.npy"), out)
    return {"sources": n_all, "kept": len(rec), "outside_root": int((~inside).sum()),
            "no_distance": int((~ok).sum()), **{f"how_{k}": int((how[inside] == k).sum()) for k in range(4)}}


def make_records(files: list[Path], prior: dr4_distance.Prior) -> dict:
    raw = net.raw_dir("gaia_dr4")
    prior_path = raw / "prior.npz"
    np.savez(prior_path, density=prior.density, counts=prior.counts, n_bins=prior.n_bins)
    todo = [f for f in files if not _stage1_path(f).exists()]
    total: dict = {}
    stats_path = raw / "stage1_stats.json"
    if stats_path.exists():
        total = json.loads(stats_path.read_text())
    t0 = time.time()
    with ProcessPoolExecutor(WORKERS, initializer=_init_worker, initargs=(str(prior_path),)) as pool:
        for i, s in enumerate(pool.map(records_for, todo, chunksize=4)):
            for k, v in s.items():
                total[k] = total.get(k, 0) + v
            if (i + 1) % 100 == 0 or i + 1 == len(todo):
                left = (len(todo) - i - 1) * (time.time() - t0) / (i + 1)
                print(f"  records: {i + 1:,}/{len(todo):,} files, about {left / 60:.0f} min left", flush=True)
                stats_path.write_text(json.dumps(total))
    return total


# ---- pass 2 and 3: the tree -----------------------------------------------------------------

class _Writer:
    def __init__(self, out_dir: Path):
        self.out_dir = out_dir
        self.points = open(out_dir / "points.bin.part", "wb")
        self.n_points = 0
        self.nodes: list[np.void] = []
        self.lut = colour_lut()

    def node(self, rec: np.ndarray, center: np.ndarray, half: float, depth: int) -> int:
        """Write a node's own points, brightest first; returns its index (children filled in later)."""
        rec = rec[np.argsort(rec["m"], kind="stable")]
        n = np.zeros((), NODE)
        n["center"], n["half"], n["depth"], n["child"] = center, half, depth, -1
        n["first"], n["count"] = self.n_points, len(rec)
        lo = center - half
        p = np.zeros(len(rec), POINT)
        for k, ax in enumerate("xyz"):
            q = np.floor((rec[ax].astype(np.float64) - lo[k]) / (2 * half) * 65536.0)
            p[ax] = np.clip(q, 0, 65535)
        p["m"] = np.clip(np.round((rec["m"] - M_ZERO) / M_STEP), 0, 255)
        p["c"] = rec["c"]
        self.points.write(p.tobytes())
        self.n_points += len(rec)
        n["m_bright"] = rec["m"].min() if len(rec) else np.inf
        n["m_faint"] = rec["m"].max() if len(rec) else np.inf
        self.nodes.append(n)
        return len(self.nodes) - 1


def _sums(rec: np.ndarray, lut: np.ndarray) -> np.ndarray:
    """[L, L r, L g, L b, L x, L y, L z, L |p|^2] for a set of stars (L = 10^(-0.4 M))."""
    L = 10 ** (-0.4 * rec["m"].astype(np.float64))
    rgb = lut[rec["c"]].astype(np.float64)
    pos = np.stack([rec["x"], rec["y"], rec["z"]], axis=1).astype(np.float64)
    return np.concatenate([[L.sum()], L @ rgb, L @ pos, [L @ (pos * pos).sum(axis=1)]])


def _set_agg(n: np.void, prefix: str, s: np.ndarray) -> None:
    L = s[0]
    n[prefix + "lum"] = L
    if L > 0:
        n[prefix + "r"], n[prefix + "g"], n[prefix + "b"] = s[1] / L, s[2] / L, s[3] / L
        c = s[4:7] / L
        n[prefix + "cx"], n[prefix + "cy"], n[prefix + "cz"] = c
        n[prefix + "rad"] = math.sqrt(max(s[7] / L - (c * c).sum(), 0.0))


def _octant(rec: np.ndarray, center: np.ndarray) -> np.ndarray:
    return ((rec["x"] > center[0]).astype(np.uint8) | ((rec["y"] > center[1]).astype(np.uint8) << 1)
            | ((rec["z"] > center[2]).astype(np.uint8) << 2))


def _child_center(center: np.ndarray, half: float, k: int) -> np.ndarray:
    return center + half / 2 * np.array([1 if k & 1 else -1, 1 if k & 2 else -1, 1 if k & 4 else -1])


def _finish(w: _Writer, idx: int, own: np.ndarray, kids: list[tuple[int, np.ndarray, float]]) -> tuple[np.ndarray, float]:
    """Set a node's aggregates from its own sums and its children's (index, sums, brightest M
    in the child's subtree). Returns (subtree sums, brightest M in the subtree)."""
    n = w.nodes[idx]
    total = own.copy()
    below_bright = np.inf
    for k, (ci, s, mb) in enumerate(kids):
        if ci < 0:
            continue
        n["child"][k] = ci
        total += s
        below_bright = min(below_bright, mb)
    n["m_bright_below"] = below_bright
    _set_agg(n, "own_", own)
    _set_agg(n, "all_", total)
    return total, min(float(n["m_bright"]), below_bright)


def build_memory(w: _Writer, rec: np.ndarray, center: np.ndarray, half: float, depth: int) -> tuple[int, np.ndarray, float]:
    """A subtree from sources in memory. -> (node index, subtree sums, brightest M)."""
    if len(rec) <= NODE_CAPACITY or depth >= MAX_DEPTH:
        idx = w.node(rec, center, half, depth)
        s, mb = _finish(w, idx, _sums(rec, w.lut), [])
        return idx, s, mb
    part = np.argpartition(rec["m"], NODE_CAPACITY)
    own, rest = rec[part[:NODE_CAPACITY]], rec[part[NODE_CAPACITY:]]
    idx = w.node(own, center, half, depth)
    oc = _octant(rest, center)
    order = np.argsort(oc, kind="stable")
    rest, oc = rest[order], oc[order]
    bounds = np.searchsorted(oc, np.arange(9))
    kids = []
    for k in range(8):
        sub = rest[bounds[k]:bounds[k + 1]]
        if len(sub) == 0:
            kids.append((-1, None, np.inf))
            continue
        kids.append(build_memory(w, sub, _child_center(center, half, k), half / 2, depth + 1))
    s, mb = _finish(w, idx, _sums(own, w.lut), kids)
    return idx, s, mb


def _blocks(files: list[Path]):
    for f in files:
        a = np.load(f, mmap_mode="r") if f.suffix == ".npy" else np.memmap(f, STAGE1, mode="r")
        for i in range(0, len(a), STREAM_BLOCK):
            yield np.asarray(a[i:i + STREAM_BLOCK])


def _count(files: list[Path]) -> int:
    n = 0
    for f in files:
        n += len(np.load(f, mmap_mode="r")) if f.suffix == ".npy" else os.path.getsize(f) // STAGE1.itemsize
    return n


def build_disk(w: _Writer, files: list[Path], n: int, center: np.ndarray, half: float, depth: int,
               tmp: Path, temporary: bool) -> tuple[int, np.ndarray, float]:
    """A subtree from sources on disk (files of STAGE1 records, n in all)."""
    if n <= MEMORY_LIMIT:
        rec = np.concatenate(list(_blocks(files))) if files else np.zeros(0, STAGE1)
        if temporary:
            for f in files:
                f.unlink()
        return build_memory(w, rec, center, half, depth)
    print(f"  node at depth {depth} ({n / 1e6:,.0f} M sources): splitting on disk", flush=True)
    # The brightest NODE_CAPACITY: every one is among its block's brightest NODE_CAPACITY.
    cand = np.concatenate([np.partition(b["m"], min(NODE_CAPACITY, len(b) - 1))[:NODE_CAPACITY] for b in _blocks(files)])
    cut = np.partition(cand, NODE_CAPACITY - 1)[NODE_CAPACITY - 1]
    ties = NODE_CAPACITY - int((cand < cut).sum())
    own_parts = []
    outs = [open(tmp / f"d{depth}_{os.getpid()}_{id(files)}_{k}.bin", "wb") for k in range(8)]
    counts = np.zeros(8, np.int64)
    for b in _blocks(files):
        sel = b["m"] < cut
        tie = np.flatnonzero(b["m"] == cut)
        if ties > 0 and len(tie):
            take = tie[:ties]
            sel[take] = True
            ties -= len(take)
        own_parts.append(b[sel])
        rest = b[~sel]
        oc = _octant(rest, center)
        for k in range(8):
            part = rest[oc == k]
            outs[k].write(part.tobytes())
            counts[k] += len(part)
    for f in outs:
        f.close()
    if temporary:
        for f in files:
            f.unlink()
    own = np.concatenate(own_parts)
    idx = w.node(own, center, half, depth)
    kids = []
    for k in range(8):
        path = Path(outs[k].name)
        if counts[k] == 0:
            path.unlink()
            kids.append((-1, None, np.inf))
            continue
        kids.append(build_disk(w, [path], int(counts[k]), _child_center(center, half, k), half / 2, depth + 1,
                               tmp, True))
    s, mb = _finish(w, idx, _sums(own, w.lut), kids)
    return idx, s, mb


def write_nodes(path: Path, nodes: np.ndarray, n_points: int) -> None:
    lut = np.zeros((256, 4), np.float32)
    lut[:, :3] = colour_lut()
    header = struct.pack("<4sHHIQdIfffI", MAGIC, VERSION, HEADER, len(nodes), n_points, ROOT_HALF, NODE_CAPACITY,
                         M_ZERO, M_STEP, MAG_MIN, NODE.itemsize)
    header += lut.tobytes()
    assert len(header) <= HEADER
    with open(path, "wb") as f:
        f.write(header + b"\0" * (HEADER - len(header)))
        f.write(nodes.tobytes())


def build_tree(build_dir: Path, stage1: list[Path]) -> dict:
    out = build_dir / "star_tree"
    out.mkdir(exist_ok=True)
    tmp = net.raw_dir("gaia_dr4") / "split"
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir(parents=True)
    w = _Writer(out)
    n = _count(stage1)
    t0 = time.time()
    root, s, mb = build_disk(w, stage1, n, np.zeros(3), ROOT_HALF, 0, tmp, False)
    w.points.close()
    os.replace(out / "points.bin.part", out / "points.bin")
    nodes = np.array(w.nodes, NODE)
    write_nodes(out / "nodes.bin", nodes, w.n_points)
    shutil.rmtree(tmp, ignore_errors=True)
    return {"stars": int(w.n_points), "nodes": int(len(nodes)), "max_depth": int(nodes["depth"].max()),
            "leaves": int(((nodes["child"] >= 0).sum(axis=1) == 0).sum()),
            "points_gb": round(w.n_points * POINT.itemsize / 1e9, 2), "minutes": round((time.time() - t0) / 60, 1)}


# ---- pass 4: light grids --------------------------------------------------------------------

GRID = 8                       # cells per axis of a node's light grid
LIGHT_MAGIC, LIGHT_VERSION, LIGHT_HEADER = b"SCTL", 1, 64
LIGHT_CELL = np.dtype([("cell", "<u2"), ("lum", "<f2"), ("r", "u1"), ("g", "u1"), ("b", "u1"), ("pad", "u1")])


def build_grids(tree_dir: Path) -> dict:
    """light.bin: for every node, its whole subtree's light in GRID^3 cells of its cube (the
    non-empty ones), so the engine can draw a node it does not open as many small blobs, not
    one. Children come after their parents in nodes.bin, so one pass from the last node up adds
    each node's grid into its parent's."""
    nodes = np.frombuffer((tree_dir / "nodes.bin").read_bytes()[HEADER:], NODE)
    pts = np.memmap(tree_dir / "points.bin", POINT, mode="r")
    lut = colour_lut().astype(np.float64)
    parent = np.full(len(nodes), -1, np.int64)
    octant = np.zeros(len(nodes), np.int64)
    for i, nd in enumerate(nodes):
        for k, c in enumerate(nd["child"]):
            if c >= 0:
                parent[c], octant[c] = i, k
    lum_code = 10 ** (-0.4 * (M_ZERO + np.arange(256) * M_STEP))
    pending: dict[int, np.ndarray] = {}   # node -> its subtree grid (GRID^3 x 4: L, L r, L g, L b)
    cells_per_node = np.zeros(len(nodes), np.uint32)
    parts = []
    t0 = time.time()
    h = GRID // 2
    for i in range(len(nodes) - 1, -1, -1):
        nd = nodes[i]
        g = pending.pop(i, None)
        if g is None:
            g = np.zeros((GRID, GRID, GRID, 4))
        p = np.asarray(pts[nd["first"]:nd["first"] + nd["count"]])
        if len(p):
            ix, iy, iz = (p[a].astype(np.int64) * GRID >> 16 for a in "xyz")
            L = lum_code[p["m"]]
            flat = (iz * GRID + iy) * GRID + ix
            own = np.zeros((GRID ** 3, 4))
            own[:, 0] = np.bincount(flat, L, GRID ** 3)
            for k in range(3):
                own[:, k + 1] = np.bincount(flat, L * lut[p["c"], k], GRID ** 3)
            g += own.reshape(GRID, GRID, GRID, 4)
        # Write its non-empty cells: light as a fraction of the subtree's (all_lum), colour as 8 bits.
        flat = g.reshape(-1, 4)
        nz = np.flatnonzero(flat[:, 0] > 0)
        total = float(flat[:, 0].sum())   # its own sum (stored magnitudes are rounded to 0.125)
        rec = np.zeros(len(nz), LIGHT_CELL)
        rec["cell"] = nz
        rec["lum"] = (flat[nz, 0] / total) if total > 0 else 0
        rgb = flat[nz, 1:] / flat[nz, :1]
        rgb /= np.maximum(rgb.max(axis=1, keepdims=True), 1e-12)
        rec["r"], rec["g"], rec["b"] = (np.round(rgb * 255).astype(np.uint8)[:, k] for k in range(3))
        parts.append((i, rec))
        cells_per_node[i] = len(nz)
        # Into the parent: this cube is one octant of the parent's, at half the resolution.
        q = parent[i]
        if q >= 0:
            pg = pending.setdefault(int(q), np.zeros((GRID, GRID, GRID, 4)))
            k = octant[i]
            ox, oy, oz = (k & 1) * h, ((k >> 1) & 1) * h, ((k >> 2) & 1) * h
            pg[oz:oz + h, oy:oy + h, ox:ox + h] += g.reshape(h, 2, h, 2, h, 2, 4).sum(axis=(1, 3, 5))
        if i % 20000 == 0:
            print(f"  light grids: {len(nodes) - i:,}/{len(nodes):,} nodes, {time.time() - t0:.0f} s", flush=True)
    parts.sort(key=lambda t: t[0])
    first = np.zeros(len(nodes), np.uint64)
    first[1:] = np.cumsum(cells_per_node.astype(np.uint64))[:-1]
    index = np.zeros(len(nodes), np.dtype([("first", "<u4"), ("count", "<u4")]))
    index["first"], index["count"] = first, cells_per_node
    header = struct.pack("<4sHHIII", LIGHT_MAGIC, LIGHT_VERSION, LIGHT_HEADER, len(nodes), GRID,
                         int(cells_per_node.sum()))
    out = tree_dir / "light.bin"
    with open(out.with_suffix(".part"), "wb") as f:
        f.write(header + b"\0" * (LIGHT_HEADER - len(header)))
        f.write(index.tobytes())
        for _, rec in parts:
            f.write(rec.tobytes())
    os.replace(out.with_suffix(".part"), out)
    return {"light_cells": int(cells_per_node.sum()), "light_mb": round(out.stat().st_size / 1e6, 1),
            "light_minutes": round((time.time() - t0) / 60, 1)}


def build(build_dir: Path, refetch: bool = False, limit: int | None = None) -> dict:
    """Everything: download (resumes), records, tree. limit: only the first files (testing)."""
    files = dr4.fetch(refetch, limit)
    print("  distance prior (DR3 sample with Bailer-Jones distances)")
    prior = dr4_distance.Prior(dr4_distance.prior_sample(refetch))
    stats = make_records(files, prior)
    stage1 = [_stage1_path(f) for f in files]
    stats.update(build_tree(build_dir, stage1))
    stats.update(build_grids(build_dir / "star_tree"))
    (build_dir / "star_tree" / "build_stats.json").write_text(json.dumps(stats, indent=2))
    print(f"  star tree: {stats['stars']:,} stars in {stats['nodes']:,} nodes (depth {stats['max_depth']}), "
          f"{stats['points_gb']} GB, built in {stats['minutes']} min")
    return stats
