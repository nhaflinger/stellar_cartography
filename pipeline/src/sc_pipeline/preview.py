"""Quick-look images of a build, for checking the data before the engine exists."""

from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
import pandas as pd  # noqa: E402

from .color import teff_to_linear_rgb  # noqa: E402
from .coords import icrs_to_galactic_lb  # noqa: E402
from .schema import StarFlags  # noqa: E402

BG = "#02040a"


def _colors(teff, alpha):
    rgb = teff_to_linear_rgb(teff) ** (1 / 2.2)
    return np.concatenate([rgb, alpha[:, None]], axis=1)


def sky_map(table: pd.DataFrame, path: Path, mag_limit: float = 7.0) -> None:
    """All-sky view from the Sun in Galactic coordinates (Aitoff), naked-eye stars."""
    t = table[(table["app_mag"] <= mag_limit) & ((table["flags"] & int(StarFlags.SUN)) == 0)]
    l, b = icrs_to_galactic_lb(t["ra_deg"], t["dec_deg"])
    lon = -np.radians(np.where(l > 180, l - 360, l))  # l increases to the left, l=0 at centre
    m = t["app_mag"].to_numpy()
    size = 0.4 * (10 ** (-0.4 * (m - mag_limit))) ** 0.55
    alpha = np.clip(0.35 + 0.1 * (mag_limit - m), 0.35, 1.0)

    fig = plt.figure(figsize=(16, 9), facecolor=BG)
    ax = fig.add_subplot(projection="aitoff", facecolor=BG)
    ax.scatter(lon, np.radians(b), s=size, c=_colors(t["teff_k"].to_numpy(), alpha), linewidths=0)
    ax.grid(color="#1b2a44", lw=0.5)
    ax.set_xticklabels([f"{d}°" for d in (150, 120, 90, 60, 30, 0, 330, 300, 270, 240, 210)],
                       color="#4a6a99", fontsize=8)
    ax.tick_params(axis="y", colors="#4a6a99", labelsize=8)
    for _, r in t[t["proper_name"].notna() & (t["app_mag"] < 1.6)].iterrows():
        ll, bb = icrs_to_galactic_lb(r.ra_deg, r.dec_deg)
        ll = -np.radians(ll - 360 if ll > 180 else ll)
        ax.annotate(r.proper_name, (ll, np.radians(bb)), xytext=(4, 3), textcoords="offset points",
                    color="#9fc3ff", fontsize=7)
    ax.set_title(f"Sky from Sol, Galactic coordinates — {len(t):,} stars to V={mag_limit}",
                 color="#cfe0ff", pad=14)
    fig.savefig(path, dpi=150, facecolor=BG)
    plt.close(fig)


def neighbourhood(table: pd.DataFrame, path: Path, radius_pc: float = 25.0) -> None:
    """Top-down (X-Y) and edge-on (X-Z) views of the stars within radius_pc of the Sun."""
    t = table[table["dist_pc"] <= radius_pc]
    M = t["abs_mag"].to_numpy()
    size = np.clip(6 * (10 ** (-0.4 * (M - 4.8))) ** 0.35, 1.0, 120)
    col = _colors(t["teff_k"].to_numpy(), np.full(len(t), 0.95))

    fig, axes = plt.subplots(1, 2, figsize=(18, 9), facecolor=BG,
                             gridspec_kw={"width_ratios": [1, 1]})
    for ax, (a, bcol, title) in zip(axes, (("x_pc", "y_pc", "top-down (X-Y)"),
                                         ("x_pc", "z_pc", "edge-on (X-Z)"))):
        ax.set_facecolor(BG)
        ax.scatter(t[a], t[bcol], s=size, c=col, linewidths=0)
        for rr in (5, 10, 15, 20, 25):
            if rr <= radius_pc:
                ax.add_patch(plt.Circle((0, 0), rr, fill=False, color="#1b2a44", lw=0.6))
        named = t[t["proper_name"].notna()]
        for _, r in named.iterrows():
            ax.annotate(r.proper_name, (r[a], r[bcol]), xytext=(3, 2), textcoords="offset points",
                        color="#9fc3ff", fontsize=6.5)
        ax.set_xlim(-radius_pc, radius_pc)
        ax.set_ylim(-radius_pc, radius_pc)
        ax.set_aspect("equal")
        ax.tick_params(colors="#4a6a99", labelsize=8)
        for s in ax.spines.values():
            s.set_color("#1b2a44")
        ax.set_xlabel("X → Galactic centre (pc)", color="#4a6a99")
        ax.set_ylabel(("Y → direction of rotation" if bcol == "y_pc" else "Z → North Galactic Pole")
                      + " (pc)", color="#4a6a99")
        ax.set_title(f"Within {radius_pc:g} pc, {title} — {len(t):,} stars", color="#cfe0ff")
    fig.tight_layout()
    fig.savefig(path, dpi=150, facecolor=BG)
    plt.close(fig)
