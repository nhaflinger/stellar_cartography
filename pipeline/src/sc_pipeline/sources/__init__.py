"""Catalog sources. Each module exposes NAME, ATTRIBUTION, fetch() and load() -> canonical table."""

from . import hyg

SOURCES = {hyg.NAME: hyg}
