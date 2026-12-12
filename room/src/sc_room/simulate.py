"""Synthetic captures: a virtual room, projector and camera standing in for the hardware.

It writes what the real rig will: the camera's pictures of every structured-light frame, once for the
room and once for each pose of the calibration board held in front of the rig (captures/), plus the
true answers the scanner should recover (truth/): both lenses, where the projector sits relative to the
camera, and the true 3D point behind every camera and projector pixel.

The camera sees, per pixel, its surface's albedo times the light falling on it: the room's ambient
light plus the projector's, which falls off with the square of the distance and the cosine of the
angle of incidence and is cut off by shadows (whatever the projector cannot see). The projector's
image is blurred a little (focus), it is never fully black (its black level), and the camera adds its
own blur, photon and read noise, then rounds to 8 bits.
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from pathlib import Path

import cv2
import numpy as np

from . import graycode, phase
from .board import Board
from .lens import Lens, Pose, relative, rotation
from .scene import Rect, Scene, box, constant, mottled, sample, textured


@dataclass
class Optics:
    projector_power: float = 9.0     # irradiance at 1 m, facing it (so 1.0 at 3 m)
    ambient: float = 0.12            # the room's own light, in the same units
    black_level: float = 0.004       # projector black / white (a 250:1 projector)
    projector_blur: float = 0.7      # projector pixels (focus)
    camera_blur: float = 0.6         # camera pixels
    read_noise: float = 1.2          # grey levels
    shot_noise: float = 0.35         # variance per grey level (photon noise)
    target_white: float = 230.0      # exposure: the brightest lit surfaces at about this grey level
    supersample: int = 2             # samples per camera pixel, each way (a sensor pixel sums the light over its area)


@dataclass
class Setup:
    camera: Lens
    projector: Lens
    camera_pose: Pose
    projector_pose: Pose
    room: list[Rect]
    board: Board
    optics: Optics = field(default_factory=Optics)
    seed: int = 0          # default_setup's (the room's surfaces)


def default_setup(camera_size=(1920, 1080), projector_size=(1920, 1080), seed: int = 0) -> Setup:
    """A living room of 5 x 4 x 2.6 m with some furniture; the rig (camera with the projector 25 cm to
    its right on a bar) stands near one corner, aimed at the opposite corner."""
    cw, ch = camera_size
    pw, ph = projector_size
    # Camera: a wide (85 degree) webcam with barrel distortion, its centre a little off.
    camera = Lens.from_fov(cw, ch, 85.0, cx=(cw - 1) / 2 + 0.004 * cw, cy=(ch - 1) / 2 - 0.003 * ch,
                           dist=(-0.12, 0.03, 0.0005, -0.0003, 0.0))
    # Projector: throw ratio 1.3, the usual 100 % offset (the lens axis at the image's bottom edge, so
    # the image rises above it), a trace of distortion.
    projector = Lens.from_fov(pw, ph, np.degrees(2 * np.arctan(0.5 / 1.3)), cx=(pw - 1) / 2 + 0.002 * pw,
                              cy=0.98 * ph, dist=(0.015, -0.01, 0.0, 0.0, 0.0))

    rig = Pose.look_at((0.8, 0.6, 1.25), (4.6, 3.6, 1.45))
    camera_pose = rig.compose(Pose(rotation((1, 0, 0), 10.0), np.zeros(3)))          # tilted up 10 degrees
    projector_pose = rig.compose(Pose(rotation((0, 1, 0), -3.0) @ rotation((1, 0, 0), 2.0),
                                      np.array([0.25, 0.0, 0.0])))                  # toed in 3, up 2

    room: list[Rect] = []
    walls = box((0, 0, 0), (5.0, 4.0, 2.6), None, "room", inward=True)
    looks = {"x-": mottled(0.75, 0.05, seed + 1), "x+": mottled(0.8, 0.06, seed + 2),
             "y-": mottled(0.72, 0.05, seed + 3), "y+": mottled(0.82, 0.05, seed + 4),
             "z-": mottled(0.35, 0.08, seed + 5, 3.0), "z+": constant(0.88)}
    for r in walls:
        r.albedo = looks[r.name.split()[-1]]
        r.name = {"x-": "wall west", "x+": "wall east", "y-": "wall south", "y+": "wall north",
                  "z-": "floor", "z+": "ceiling"}[r.name.split()[-1]]
        room.append(r)
    room += box((3.9, 2.9, 0.0), (4.7, 3.9, 1.1), mottled(0.45, 0.05, seed + 6), "cabinet")
    room += box((1.6, 3.15, 0.0), (3.3, 3.95, 0.85), mottled(0.3, 0.04, seed + 7), "sofa")
    room += box((3.0, 1.6, 0.0), (3.5, 2.1, 0.55), constant(0.6), "table")
    room += box((4.55, 1.2, 1.0), (4.95, 2.4, 1.6), constant(0.55), "shelf")
    return Setup(camera, projector, camera_pose, projector_pose, room, Board(), seed=seed)


class Renderer:
    def __init__(self, setup: Setup, rng: np.random.Generator):
        self.s = setup
        self.rng = rng
        cam = setup.camera
        self.dirs_dev = cam.rays(cam.pixel_grid())
        n = setup.optics.supersample
        ys, xs = np.mgrid[0:cam.height * n, 0:cam.width * n]
        sub = np.stack([xs.ravel(), ys.ravel()], 1) / n + (0.5 / n - 0.5)
        self.dirs = cam.rays(sub) @ setup.camera_pose.R.T  # the samples' rays, in the world

    def light(self, scene: Scene):
        """Per camera pixel: the surface point, its albedo, the projector pixel lighting it and the
        projector's irradiance there (0 where it does not reach)."""
        s = self.s
        hits = scene.cast(s.camera_pose.t, self.dirs)
        hit = np.isfinite(hits.t)
        X = s.camera_pose.t + self.dirs * np.where(hit, hits.t, 0.0)[:, None]
        albedo = scene.albedo(hits)
        normals = scene.normals(hits)
        uv = np.full((len(X), 2), -1e4)
        E = np.zeros(len(X))
        xp = s.projector_pose.to_device(X)
        front = hit & (xp[:, 2] > 0.05)
        uv[front] = s.projector.project(xp[front])
        P = s.projector
        inside = front & (uv[:, 0] >= -0.5) & (uv[:, 0] <= P.width - 0.5) & (uv[:, 1] >= -0.5) & (uv[:, 1] <= P.height - 0.5)
        v = X[inside] - s.projector_pose.t
        dist = np.linalg.norm(v, axis=1)
        v /= dist[:, None]
        seen = scene.cast(s.projector_pose.t, v)
        lit = seen.t >= dist * (1 - 1e-6) - 1e-4
        cosi = np.abs(np.sum(normals[inside] * v, axis=1))
        e = np.where(lit, s.optics.projector_power * cosi / dist ** 2, 0.0)
        E[np.flatnonzero(inside)] = e
        uv[~(E > 0)] = -1e4
        return X, hit, albedo, uv, E

    def frames(self, scene: Scene, frames: dict[str, np.ndarray]) -> dict[str, np.ndarray]:
        s, o = self.s, self.s.optics
        cam = s.camera
        X, hit, albedo, uv, E = self.light(scene)
        white = albedo * (o.ambient + E)
        exposure = o.target_white / max(np.percentile(white[hit], 99.5), 1e-6)
        n = o.supersample
        out = {}
        for name, pat in frames.items():
            p = pat.astype(np.float32) / 255.0
            p = o.black_level + (1 - o.black_level) * p
            if o.projector_blur > 0:
                p = cv2.GaussianBlur(p, (0, 0), o.projector_blur)
            lum = sample(p, uv[:, 0], uv[:, 1])
            img = (exposure * albedo * (o.ambient + E * lum)).reshape(cam.height * n, cam.width * n).astype(np.float32)
            if n > 1:
                img = cv2.resize(img, (cam.width, cam.height), interpolation=cv2.INTER_AREA)
            if o.camera_blur > 0:
                img = cv2.GaussianBlur(img, (0, 0), o.camera_blur)
            img = img + self.rng.normal(0.0, 1.0, img.shape).astype(np.float32) * np.sqrt(
                o.read_noise ** 2 + o.shot_noise * np.maximum(img, 0))
            out[name] = np.clip(np.round(img), 0, 255).astype(np.uint8)
        return out

    def points(self, scene: Scene) -> np.ndarray:
        """The true surface point behind each camera pixel, in the camera's frame (NaN: none)."""
        hits = scene.cast(self.s.camera_pose.t, self.dirs_dev @ self.s.camera_pose.R.T)
        X = self.dirs_dev * hits.t[:, None]
        X[~np.isfinite(hits.t)] = np.nan
        return X.reshape(self.s.camera.height, self.s.camera.width, 3).astype(np.float32)


def projector_points(setup: Setup, scene: Scene) -> np.ndarray:
    """The true surface point behind each projector pixel, in the camera's frame (NaN: none)."""
    P = setup.projector
    d = P.rays(P.pixel_grid()) @ setup.projector_pose.R.T
    hits = scene.cast(setup.projector_pose.t, d)
    X = setup.projector_pose.t + d * hits.t[:, None]
    Xc = setup.camera_pose.to_device(X)
    Xc[~np.isfinite(hits.t)] = np.nan
    return Xc.reshape(P.height, P.width, 3).astype(np.float32)


def board_poses(setup: Setup, count: int, rng: np.random.Generator) -> list[Pose]:
    """Poses of the board held in front of the rig: 1-1.8 m out, inside both fields of view, tilted
    up to 40 degrees either way (the tilts are what pin down the lenses)."""
    room = Scene(setup.room)
    b = setup.board
    out = []
    tries = 0
    while len(out) < count and tries < 20000:
        tries += 1
        P = setup.projector
        px = np.array([[rng.uniform(0.25, 0.75) * P.width, rng.uniform(0.3, 0.75) * P.height]])
        ray = (P.rays(px) @ setup.projector_pose.R.T)[0]
        d = rng.uniform(1.0, 1.8)
        centre = setup.projector_pose.t + ray * d
        if room.cast(setup.projector_pose.t, ray[None]).t[0] < d + 0.3:
            continue
        # Facing the rig, then tilted and turned.
        mid = 0.5 * (setup.camera_pose.t + setup.projector_pose.t)
        face = Pose.look_at(mid, centre)  # its z points from the rig at the board
        tilt = rotation((1, 0, 0), rng.uniform(-40, 40)) @ rotation((0, 1, 0), rng.uniform(-40, 40)) @ \
            rotation((0, 0, 1), rng.uniform(-20, 20))
        R = face.R @ tilt
        origin = centre - R @ np.array([b.width / 2, b.height / 2, 0.0])
        pose = Pose(R, origin)
        corners = pose.to_world(np.array([[0, 0, 0], [b.width, 0, 0], [0, b.height, 0], [b.width, b.height, 0]], float))
        ok = True
        for lens, lp, margin in ((setup.camera, setup.camera_pose, 20), (setup.projector, setup.projector_pose, 10)):
            xd = lp.to_device(corners)
            if (xd[:, 2] < 0.3).any():
                ok = False
                break
            uv = lens.project(xd)
            if (uv[:, 0] < margin).any() or (uv[:, 0] > lens.width - margin).any() or \
               (uv[:, 1] < margin).any() or (uv[:, 1] > lens.height - margin).any():
                ok = False
                break
        # Seen from the front by both (not edge-on).
        n = R[:, 2]
        for lp in (setup.camera_pose, setup.projector_pose):
            if abs(n @ ((centre - lp.t) / np.linalg.norm(centre - lp.t))) < 0.45:
                ok = False
        if ok:
            out.append(pose)
    if len(out) < count:
        raise RuntimeError(f"found only {len(out)} board poses")
    return out


def board_rect(setup: Setup, pose: Pose) -> Rect:
    b = setup.board
    tex = textured(b.image(), black=0.04, white=0.85)
    return Rect(pose.t, pose.R[:, 0] * b.width, pose.R[:, 1] * b.height, tex, "board")


def simulate(out: Path, setup: Setup | None = None, boards: int = 10, seed: int = 0, log=print) -> None:
    setup = setup or default_setup(seed=seed)
    rng = np.random.default_rng(seed)
    out = Path(out)
    cap, truth = out / "captures", out / "truth"
    cap.mkdir(parents=True, exist_ok=True)
    truth.mkdir(parents=True, exist_ok=True)
    P = setup.projector
    pats = graycode.patterns(P.width, P.height) | phase.patterns(P.width, P.height)
    renderer = Renderer(setup, rng)

    def write(dirname: str, frames: dict[str, np.ndarray]):
        d = cap / dirname
        d.mkdir(exist_ok=True)
        for name, img in frames.items():
            cv2.imwrite(str(d / f"{name}.png"), img)

    room = Scene(setup.room)
    log(f"room: rendering {len(pats)} frames at {setup.camera.width} x {setup.camera.height}")
    write("room", renderer.frames(room, pats))
    np.save(truth / "camera_points.npy", renderer.points(room))
    E = renderer.light(room)[4]
    n = setup.optics.supersample
    lit = (E > 0).reshape(setup.camera.height, n, setup.camera.width, n).all(axis=(1, 3))
    np.save(truth / "camera_lit.npy", lit)
    np.save(truth / "projector_points.npy", projector_points(setup, room))

    # Their own random stream, so they do not change with what is rendered before them.
    poses = board_poses(setup, boards, np.random.default_rng([seed, 1]))
    for k, pose in enumerate(poses):
        log(f"board {k + 1} / {boards}")
        write(f"board_{k:02d}", renderer.frames(Scene(setup.room + [board_rect(setup, pose)]), pats))

    rig = {"projector": {"width": P.width, "height": P.height}, "board": setup.board.to_dict()}
    (cap / "rig.json").write_text(json.dumps(rig, indent=2))
    R, T = relative(setup.camera_pose, setup.projector_pose)
    t = {"camera": setup.camera.to_dict(), "projector": setup.projector.to_dict(),
         "camera_pose": setup.camera_pose.to_dict(), "projector_pose": setup.projector_pose.to_dict(),
         "R": R.tolist(), "T": T.tolist(), "board_poses": [p.to_dict() for p in poses],
         "optics": setup.optics.__dict__,
         "setup": {"camera_size": [setup.camera.width, setup.camera.height],
                   "projector_size": [P.width, P.height], "seed": setup.seed}}
    (truth / "truth.json").write_text(json.dumps(t, indent=2))


def load_setup(run: Path) -> Setup:
    """The default setup a run was simulated with (its sizes and seed, from truth.json)."""
    t = json.loads((Path(run) / "truth" / "truth.json").read_text())["setup"]
    return default_setup(tuple(t["camera_size"]), tuple(t["projector_size"]), int(t["seed"]))
