"""Coordinate transforms (vectorised with numpy)."""

import numpy as np

# ICRS -> Galactic rotation matrix A_G' (Hipparcos Vol. 1 §1.5.3; also used by the Gaia
# documentation). r_gal = A_G @ r_icrs. Row 0 is the Galactic-centre direction in ICRS.
A_G = np.array(
    [
        [-0.0548755604162154, -0.8734370902348850, -0.4838350155487132],
        [+0.4941094278755837, -0.4448296299600112, +0.7469822444972189],
        [-0.8676661490190047, -0.1980763734312015, +0.4559837761750669],
    ]
)


def radec_to_unit(ra_deg, dec_deg) -> np.ndarray:
    """ICRS RA/Dec in degrees -> (N, 3) unit vectors in ICRS Cartesian."""
    ra = np.radians(np.asarray(ra_deg, dtype=np.float64))
    dec = np.radians(np.asarray(dec_deg, dtype=np.float64))
    cd = np.cos(dec)
    return np.stack([cd * np.cos(ra), cd * np.sin(ra), np.sin(dec)], axis=-1)


def icrs_to_galactic_xyz(ra_deg, dec_deg, dist_pc) -> np.ndarray:
    """ICRS RA/Dec (deg) + distance (pc) -> (N, 3) heliocentric Galactic Cartesian (pc)."""
    u = radec_to_unit(ra_deg, dec_deg) @ A_G.T
    return u * np.asarray(dist_pc, dtype=np.float64)[..., None]


def icrs_to_galactic_lb(ra_deg, dec_deg) -> tuple[np.ndarray, np.ndarray]:
    """ICRS RA/Dec (deg) -> Galactic longitude l in [0, 360) and latitude b (deg)."""
    g = radec_to_unit(ra_deg, dec_deg) @ A_G.T
    l = np.degrees(np.arctan2(g[..., 1], g[..., 0])) % 360.0
    b = np.degrees(np.arcsin(np.clip(g[..., 2], -1.0, 1.0)))
    return l, b


def absolute_magnitude(app_mag, dist_pc) -> np.ndarray:
    """Distance modulus, ignoring extinction."""
    return np.asarray(app_mag) - 5.0 * np.log10(np.asarray(dist_pc, dtype=np.float64)) + 5.0
