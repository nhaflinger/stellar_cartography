import numpy as np

from sc_room import graycode


def test_patterns_decode_to_their_own_pixels():
    w, h = 100, 37
    pats = graycode.patterns(w, h)
    assert list(pats) == graycode.names(w, h)
    col, row, valid = graycode.decode(pats, w, h)
    assert valid.all()
    assert (col == np.arange(w)[None, :]).all()
    assert (row == np.arange(h)[:, None]).all()


def test_neighbouring_codes_differ_in_one_bit():
    g = np.arange(1024) ^ (np.arange(1024) >> 1)
    diff = g[1:] ^ g[:-1]
    assert (diff & (diff - 1) == 0).all()
    assert (graycode.gray_to_binary(g) == np.arange(1024)).all()


def test_dark_pixels_are_invalid():
    w, h = 64, 16
    pats = {k: v.copy() for k, v in graycode.patterns(w, h).items()}
    for v in pats.values():
        v[:, :8] = 30  # a shadow: the same grey whatever is projected
    _, _, valid = graycode.decode(pats, w, h)
    assert not valid[:, :8].any() and valid[:, 8:].all()
