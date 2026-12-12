"""What a viewer in the simulated room sees: a test card projected as it is, corrected with the scan
for their eye point (warp.prewarp), and with its brightness evened out as well (warp.brightness_gain).
Writes, into RUN/preview/: uncorrected.png, corrected_shape.png, corrected.png, side_by_side.png, the
intended picture and the frame sent to the projector."""

from __future__ import annotations

import copy
import json
from pathlib import Path

import cv2
import numpy as np

from . import simulate as sim
from .lens import Lens, Pose
from .scene import Scene
from .warp import brightness_gain, prewarp


def test_card(w: int, h: int) -> np.ndarray:
    """A grid with circles and a title: bends and stretches show at a glance."""
    img = np.zeros((h, w, 3), np.uint8)
    img[:] = (60, 25, 10)
    s = h / 900
    for x in np.linspace(0, w - 1, 17).astype(int):
        cv2.line(img, (x, 0), (x, h - 1), (230, 230, 230), max(1, round(3 * s)))
    for y in np.linspace(0, h - 1, 10).astype(int):
        cv2.line(img, (0, y), (w - 1, y), (230, 230, 230), max(1, round(3 * s)))
    cv2.rectangle(img, (0, 0), (w - 1, h - 1), (40, 200, 255), max(2, round(8 * s)))
    cv2.circle(img, (w // 2, h // 2), h // 3, (60, 220, 90), max(2, round(10 * s)))
    for cx in (w // 6, 5 * w // 6):
        cv2.circle(img, (cx, h // 2), h // 8, (230, 120, 255), max(2, round(8 * s)))
    text, font, scale = "STELLAR CARTOGRAPHY", cv2.FONT_HERSHEY_DUPLEX, 2.0 * s
    (tw, th), _ = cv2.getTextSize(text, font, scale, max(1, round(4 * s)))
    cv2.putText(img, text, ((w - tw) // 2, (h + th) // 2), font, scale, (255, 255, 255), max(1, round(4 * s)), cv2.LINE_AA)
    return img


def default_eye(setup: sim.Setup) -> tuple[Pose, np.ndarray]:
    """A viewer 1 m in front of the rig, 0.8 m to its left and 30 cm higher, and the point they look
    at: the middle of the projected area."""
    room = Scene(setup.room)
    P = setup.projector
    mid = P.rays(np.array([[P.width / 2, P.height / 2]])) @ setup.projector_pose.R.T
    target = setup.projector_pose.t + mid[0] * room.cast(setup.projector_pose.t, mid).t[0]
    cam = setup.camera_pose
    fwd = cam.R[:, 2] * np.array([1, 1, 0])
    fwd /= np.linalg.norm(fwd)
    eye = cam.t + 1.0 * fwd - 0.8 * cam.R[:, 0] + np.array([0, 0, 0.3])
    return Pose.look_at(eye, target), target


def fitting_view(setup: sim.Setup, eye: Pose, size=(1600, 900)) -> Lens:
    """The widest view from the eye (whole degrees) whose frame lies entirely where the projector
    reaches."""
    room = Scene(setup.room)
    P = setup.projector
    for fov in range(80, 5, -1):
        view = Lens.from_fov(*size, fov)
        edge = np.concatenate([np.c_[np.linspace(0, size[0] - 1, 40), np.full(40, y)] for y in (0, size[1] - 1)] +
                              [np.c_[np.full(40, x), np.linspace(0, size[1] - 1, 40)] for x in (0, size[0] - 1)])
        d = view.rays(edge) @ eye.R.T
        X = eye.t + d * room.cast(eye.t, d).t[:, None]
        xp = setup.projector_pose.to_device(X)
        if (xp[:, 2] <= 0).any():
            continue
        uv = P.project(xp)
        if ((uv[:, 0] > 2) & (uv[:, 0] < P.width - 3) & (uv[:, 1] > 2) & (uv[:, 1] < P.height - 3)).all():
            return view
    raise RuntimeError("the projector does not reach the viewer's view")


def preview(run: Path, log=print) -> Path:
    run = Path(run)
    setup = sim.load_setup(run)
    truth = json.loads((run / "truth" / "truth.json").read_text())
    cam_pose = Pose.from_dict(truth["camera_pose"])
    pmap = np.load(run / "scan" / "projector_map.npy")
    eye, _ = default_eye(setup)
    view = fitting_view(setup, eye)
    card = test_card(view.width, view.height)

    # Where the viewer stands, in the camera's frame (what the user tells the system).
    eye_cam = Pose(cam_pose.R.T @ eye.R, cam_pose.to_device(eye.t))
    shape_only = prewarp(pmap, view, eye_cam, card)
    response = np.load(run / "scan" / "projector_response.npy")
    corrected = prewarp(pmap, view, eye_cam, card, brightness_gain(response))
    partly = prewarp(pmap, view, eye_cam, card, brightness_gain(response, percentile=25))
    plain = cv2.resize(card, (setup.projector.width, setup.projector.height), interpolation=cv2.INTER_AREA)

    # The viewer's eye: a noiseless camera a little wider than the view.
    seen = copy.deepcopy(setup)
    fov = np.degrees(2 * np.arctan(0.5 * view.width / view.K[0, 0]))
    seen.camera = Lens.from_fov(1600, 900, fov + 22)
    seen.camera_pose = eye
    seen.optics.read_noise = seen.optics.shot_noise = 0.0
    seen.optics.ambient = 0.06
    r = sim.Renderer(seen, np.random.default_rng(0))
    room = Scene(setup.room)

    def render(img):
        return np.dstack([r.frames(room, {"c": np.ascontiguousarray(img[..., k])})["c"] for k in range(3)])

    # The eye adapts to the brightest things in view: a picture dimmed all over by the brightness
    # correction looks about as bright as the uncorrected one, a few seconds later in a dark room. So
    # each view is scaled to the uncorrected one's highlights (99.5th percentile), by at most 2x.
    reference = render(plain)

    def look(img):
        v = render(img).astype(np.float32)
        scale = np.clip(np.percentile(reference, 99.5) / max(np.percentile(v, 99.5), 1.0), 1.0, 2.0)
        return np.clip(np.round(v * scale), 0, 255).astype(np.uint8)

    out = run / "preview"
    out.mkdir(exist_ok=True)
    views = [(reference, "uncorrected.png", "as it is"),
             (look(shape_only), "corrected_shape.png", "shape corrected for this eye point"),
             (look(corrected), "corrected.png", "shape and brightness corrected"),
             (look(partly), "corrected_partly.png", "dimmest quarter left a little dim")]
    for img, name, label in views:
        cv2.putText(img, label, (24, 56), cv2.FONT_HERSHEY_SIMPLEX, 1.5, (255, 255, 255), 3, cv2.LINE_AA)
        cv2.imwrite(str(out / name), img)

    def strip(imgs, name):
        gap = np.full((imgs[0].shape[0], 16, 3), 255, np.uint8)
        row = np.hstack([x for img in imgs for x in (img, gap)][:-1])
        cv2.imwrite(str(out / name), cv2.resize(row, (row.shape[1] // 2, row.shape[0] // 2), interpolation=cv2.INTER_AREA))

    strip([v[0] for v in views[:3]], "side_by_side.png")
    # No brightness correction, the default (even everywhere), and with the dimmest quarter left a little dim.
    strip([v[0] for v in views[1:]], "brightness.png")
    cv2.imwrite(str(out / "picture.png"), card)
    cv2.imwrite(str(out / "projector_frame.png"), corrected)
    log(f"viewer at {np.round(eye.t, 2).tolist()} m, a {fov:.0f} degree view -> {out}")
    return out
