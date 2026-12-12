import numpy as np

from sc_room.lens import Lens, Pose, relative, rotation


def test_pixels_round_trip_through_rays():
    lens = Lens.from_fov(640, 360, 85.0, dist=(-0.12, 0.03, 0.0005, -0.0003, 0.0))
    px = lens.pixel_grid(step=17)
    back = lens.project(lens.rays(px))
    assert np.abs(back - px).max() < 1e-6


def test_relative_pose_matches_opencv_convention():
    cam = Pose.look_at((0, 0, 1), (3, 1, 1.2))
    proj = cam.compose(Pose(rotation((0, 1, 0), -3.0), np.array([0.25, 0, 0])))
    R, T = relative(cam, proj)
    X = np.array([[2.0, 0.7, 1.4]])
    assert np.allclose(cam.to_device(X) @ R.T + T, proj.to_device(X))
