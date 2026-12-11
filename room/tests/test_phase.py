import numpy as np

from sc_room import graycode, phase


def _blurred(pats, shift):
    """A camera that sees the projector shifted by a fraction of a pixel, dimmer and offset."""
    out = {}
    for k, v in pats.items():
        f = v.astype(np.float64)
        f = (1 - shift) * f + shift * np.roll(f, -1, axis=1)
        out[k] = np.clip(np.round(20 + 0.7 * f), 0, 255).astype(np.uint8)
    return out


def test_phase_gives_subpixel_columns():
    w, h, shift = 200, 40, 0.3
    pats = graycode.patterns(w, h) | phase.patterns(w, h)
    col, row, valid, method = phase.positions(_blurred(pats, shift), w, h)
    assert method == "phase"
    inner = valid[:, 2:-20]
    assert inner.mean() > 0.95
    err = (col - (np.arange(w)[None, :] + shift))[:, 2:-20][inner]
    assert np.abs(err).max() < 0.08
    assert np.abs(row - np.arange(h)[:, None])[valid].max() < 0.08


def test_without_phase_frames_falls_back_to_gray():
    w, h = 64, 16
    _, _, valid, method = phase.positions(graycode.patterns(w, h), w, h)
    assert method == "gray" and valid.any()
