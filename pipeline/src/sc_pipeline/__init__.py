"""Stellar Cartography data pipeline.

Every catalog source (Hipparcos/HYG now, Gaia later) is converted into one
canonical star table (see ``schema``), from which engine files are exported.
"""

from pathlib import Path
import os

__version__ = "0.1.0"

REPO_ROOT = Path(__file__).resolve().parents[3]


def data_dir() -> Path:
    """Root for downloaded and built data. Override with SC_DATA_DIR (e.g. an external drive)."""
    return Path(os.environ.get("SC_DATA_DIR", REPO_ROOT / "data"))
