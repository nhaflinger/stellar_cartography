"""The Solar System: planets, dwarf planets, notable small bodies, and moons.

Writes solar_system.tsv (one row per body: orbital elements to place it on any date, physical
parameters, orientation and appearance), textures/ (global image maps) and shapes/ (meshes of
irregular bodies, solar_shapes.py) into the build. The engine propagates the elements to the
viewing date.

Bodies: the planets; the dwarf planets and other large minor bodies; small bodies visited by
spacecraft, imaged by radar, or otherwise notable (near-Earth and main-belt asteroids, Jupiter
trojans, centaurs, comets, a Kuiper-belt object, the interstellar objects), each with its
dynamical category; the major moons and the notable small ones (Saturn's ring moons, co-orbitals
and trojans, Pluto's small moons, inner moons of Jupiter and Neptune); and moons of small bodies.

Sources (cached in data/raw/solar/):
  JPL "Approximate Positions of the Planets", Table 1 (Standish): Keplerian elements and rates,
      mean ecliptic and equinox of J2000, valid 1800-2050. Earth's row is the Earth-Moon
      barycentre.
  JPL "Planetary Satellite Mean Elements": mean elements of each moon, with the precession
      periods of its periapsis and node, on its local Laplace plane (the Moon: the ecliptic).
      Their epoch is J2000 and their periods are rounded, which leaves some moons tens of degrees
      out by now, so each moon's mean anomaly and mean motion are refitted to JPL Horizons
      positions around REFIT_EPOCH_JD (see refit_moon).
  JPL Small-Body Database API: osculating heliocentric elements of the dwarf planets and other
      large minor bodies (for Pluto, the Pluto-Charon barycentre), with their physical data.
  JPL "Planetary Physical Parameters" and "Planetary Satellite Physical Parameters": radii,
      masses, rotation periods, V(1,0) and albedos.
  IAU WGCCRE (Archinal et al. 2018, Celest. Mech. Dyn. Astr. 130:22): rotation poles and prime
      meridians, so the image maps face the right way (constant terms only); for the small
      moons and visited small bodies, from NAIF's PCK (pck00011.tpc), which carries the IAU
      models with their radii.
  Moons of small bodies (Dimorphos, Menoetius, Dysnomia, Weywot, Vanth): JPL Horizons
      satellite solutions, relative to their primary; the orbit is fitted to Horizons from a
      published period (see small_body_moons).
  Shape models: PDS Small Bodies Node, JAXA (see solar_shapes.py).
  Image maps: the planets and the Moon from Solar System Scope (CC BY 4.0), based on NASA
      mission data; moons, dwarf planets and asteroids from the USGS and NASA/JPL mission mosaics
      (public domain; see solar_maps.py). Bodies with no real global map are given none (the
      engine shades them in their mean colour), rather than an invented one.
"""

import html
import json
import math
import re
import shutil
from pathlib import Path

import numpy as np
import pandas as pd

from .net import cached, get, raw_dir
from .solar_maps import MOON_MAPS, build_map
from .solar_shapes import SHAPES, build_shape, slug
from .solar_synth import CREDIT as SYNTH_CREDIT
from .solar_synth import build_synthetic_maps

ATTRIBUTION = [
    "Solar System ephemerides and physical data: NASA/JPL Solar System Dynamics (ssd.jpl.nasa.gov), "
    "Small-Body Database; rotation models: IAU WGCCRE (Archinal et al. 2018)",
    "Planet image maps: Solar System Scope (www.solarsystemscope.com), CC BY 4.0, based on NASA data",
    "Moon, dwarf planet and asteroid image maps: USGS Astrogeology Science Center and NASA/JPL mission mosaics "
    "(Voyager, Galileo, Cassini, New Horizons, Dawn, Viking), public domain",
    "Small-body shape models: PDS Small Bodies Node (Thomas, Gaskell, Stooke, Hudson & Ostro, Nolan, Brozovic, "
    "Rosetta OSIRIS, Deep Impact, Stardust, DART, New Horizons teams) and JAXA DARTS (Hayabusa2); rotation "
    "models of small bodies: NAIF PCK (pck00011)",
]

PLANET_ELEMENTS_URL = "https://ssd.jpl.nasa.gov/planets/approx_pos.html"
PLANET_PHYS_URL = "https://ssd.jpl.nasa.gov/planets/phys_par.html"
SAT_ELEMENTS_URL = "https://ssd.jpl.nasa.gov/sats/elem/"
SAT_PHYS_URL = "https://ssd.jpl.nasa.gov/sats/phys_par/"
SBDB_API = "https://ssd-api.jpl.nasa.gov/sbdb.api"
HORIZONS_API = "https://ssd.jpl.nasa.gov/api/horizons.api"
TEXTURE_URL = "https://www.solarsystemscope.com/textures/download/"

AU_KM = 149_597_870.7
OBLIQUITY_J2000_DEG = 23.43928
REFIT_EPOCH_JD = 2461041.5  # 2026-01-01 TDB: moons' elements are re-anchored here
# Spans (days) back from the refit epoch over which each moon's mean motion is refined, each
# short enough that the previous step's rate error cannot wrap the phase by half a turn.
REFIT_SPANS_D = (3.0, 30.0, 365.25, 3652.5)
ECC_FIT_SAMPLES = 16
SMALL_BODY_MOON_SPANS_D = (3.0, 30.0, 365.25)
STALE_EPOCH_D = 730.0  # older SBDB elements are replaced by Horizons' (see minor_bodies)
# Moons whose longitude librates in a resonance (co-orbitals swapping orbits, trojans of Tethys and
# Dione, moons in resonance with Mimas or Titan): a periodic term is fitted to their phase over
# LIBRATION_SPAN_D (see fit_libration).
LIBRATING = {"Janus", "Epimetheus", "Telesto", "Calypso", "Helene", "Polydeuces", "Methone", "Anthe", "Hyperion"}
LIBRATION_SPAN_D = 6000.0
LIBRATION_STEP_D = 20.0
LIBRATION_PERIODS_D = (150.0, 4000.0)  # the range searched
LIBRATION_HARMONICS = 3
# Moons given Horizons' osculating elements instead of a refit of the mean elements: Nereid's
# orbit is too eccentric for the refit's phase steps.
OSCULATING = {"Nereid"}
# Horizons ids of the planets (their body centres); a moon's is its code in the satellite tables.
HORIZONS_ID = {"Earth": "399", "Mars": "499", "Jupiter": "599", "Saturn": "699", "Uranus": "799",
               "Neptune": "899", "Pluto": "999"}
J2000_JD = 2451545.0
DAYS_PER_CENTURY = 36525.0

PLANETS = ["Mercury", "Venus", "Earth", "Mars", "Jupiter", "Saturn", "Uranus", "Neptune"]

PCK_URL = "https://naif.jpl.nasa.gov/pub/naif/generic_kernels/pck/pck00011.tpc"

# Minor bodies orbiting the Sun: SBDB designation. Their kind and dynamical category come from
# the SBDB orbit class and elements (classify), except the IAU's five dwarf planets.
MINOR_BODIES = {
    # Dwarf planets and other large bodies.
    "Pluto": "134340", "Ceres": "1", "Eris": "136199", "Haumea": "136108", "Makemake": "136472",
    "Vesta": "4", "Pallas": "2", "Hygiea": "10",
    "Gonggong": "225088", "Quaoar": "50000", "Sedna": "90377", "Orcus": "90482",
    # Near-Earth asteroids: visited (Eros, Itokawa, Ryugu, Bennu, Didymos) or imaged by radar.
    "Eros": "433", "Itokawa": "25143", "Ryugu": "162173", "Bennu": "101955", "Didymos": "65803",
    "Apophis": "99942", "Toutatis": "4179", "Geographos": "1620", "Castalia": "4769", "Golevka": "6489",
    # Main belt: visited (Gaspra, Ida, Mathilde, Steins, Lutetia, Donaldjohanson), Psyche (the
    # Psyche mission's target), Kleopatra (radar; the "dog bone").
    "Gaspra": "951", "Ida": "243", "Mathilde": "253", "Steins": "2867", "Lutetia": "21",
    "Donaldjohanson": "52246", "Psyche": "16", "Kleopatra": "216",
    # Jupiter trojans: Lucy's targets.
    "Eurybates": "3548", "Polymele": "15094", "Leucus": "11351", "Orus": "21900", "Patroclus": "617",
    # Centaurs.
    "Chiron": "2060", "Chariklo": "10199",
    # Comets visited by spacecraft.
    "1P/Halley": "1P", "9P/Tempel 1": "9P", "81P/Wild 2": "81P", "103P/Hartley 2": "103P",
    "67P/Churyumov-Gerasimenko": "67P",
    # The Kuiper belt: New Horizons' second target.
    "Arrokoth": "486958",
    # Interstellar objects (hyperbolic orbits).
    "1I/'Oumuamua": "1I", "2I/Borisov": "2I", "3I/ATLAS": "3I",
}
DWARF_PLANETS = {"Pluto", "Ceres", "Eris", "Haumea", "Makemake"}

# Moons, from the JPL satellite tables: the major moons (every moon at least ~200 km in radius,
# plus Mars' two) and notable small ones. Geometric albedos (the tables do not list them): JPL /
# NASA fact sheets, Thomas et al. 2013 and Verbiscer et al. 2007 (Saturn's), Weaver et al. 2016
# (Pluto's); those of Daphnis, Methone, Pallene, Anthe, Aegaeon and Polydeuces are assumed
# (no measurement), like their icy neighbours'.
MOONS = {
    "Moon": 0.12, "Phobos": 0.071, "Deimos": 0.068,
    "Io": 0.63, "Europa": 0.67, "Ganymede": 0.43, "Callisto": 0.22,
    "Mimas": 0.962, "Enceladus": 1.375, "Tethys": 1.229, "Dione": 0.998, "Rhea": 0.949,
    "Titan": 0.22, "Iapetus": 0.25,
    "Miranda": 0.32, "Ariel": 0.39, "Umbriel": 0.21, "Titania": 0.27, "Oberon": 0.23,
    "Triton": 0.76, "Proteus": 0.096,
    "Charon": 0.38,
    # Small moons.
    "Amalthea": 0.09, "Thebe": 0.047,
    "Pan": 0.5, "Daphnis": 0.5, "Atlas": 0.4, "Prometheus": 0.6, "Pandora": 0.5, "Janus": 0.71,
    "Epimetheus": 0.73, "Aegaeon": 0.5, "Methone": 0.5, "Anthe": 0.5, "Pallene": 0.5, "Telesto": 1.0,
    "Calypso": 1.34, "Helene": 1.67, "Polydeuces": 0.5, "Hyperion": 0.3, "Phoebe": 0.081,
    "Larissa": 0.09, "Nereid": 0.155,
    "Nix": 0.56, "Hydra": 0.83, "Kerberos": 0.56, "Styx": 0.65,
}

# What sets the small moons apart (shown with the kind).
MOON_CATEGORY = {
    "Amalthea": "inner moon (feeds the gossamer ring)", "Thebe": "inner moon (feeds the gossamer ring)",
    "Pan": "ring moon (in the Encke Gap)", "Daphnis": "ring moon (in the Keeler Gap)",
    "Atlas": "ring moon (A ring's outer edge)", "Prometheus": "F-ring shepherd", "Pandora": "F-ring shepherd",
    "Janus": "co-orbital (swaps orbits with Epimetheus)", "Epimetheus": "co-orbital (swaps orbits with Janus)",
    "Aegaeon": "ring moon (in the G ring arc)", "Methone": "Alkyonide (between Mimas and Enceladus)",
    "Anthe": "Alkyonide (between Mimas and Enceladus)", "Pallene": "Alkyonide (between Mimas and Enceladus)",
    "Telesto": "trojan of Tethys (leading, L4)", "Calypso": "trojan of Tethys (trailing, L5)",
    "Helene": "trojan of Dione (leading, L4)", "Polydeuces": "trojan of Dione (trailing, L5)",
    "Hyperion": "in 4:3 resonance with Titan; chaotic rotation",
    "Phoebe": "irregular (retrograde, captured)", "Larissa": "inner moon", "Proteus": "inner moon",
    "Nereid": "irregular (highly eccentric)",
    "Nix": "circumbinary (orbits Pluto and Charon)", "Hydra": "circumbinary (orbits Pluto and Charon)",
    "Kerberos": "circumbinary (orbits Pluto and Charon)", "Styx": "circumbinary (orbits Pluto and Charon)",
}

# Moons placed relative to the barycentre of their planet and its large moon, not the planet.
ORBIT_BARYCENTRE = {"Nix", "Hydra", "Kerberos", "Styx"}
# Horizons ids of system barycentres.
HORIZONS_BARYCENTRE = {"Pluto": "9"}

# Moons of small bodies: Horizons satellite id, the primary's SBDB name, a starting sidereal
# period (days), and radius (km), geometric albedo, mass (kg, NaN if unknown), category.
# Dimorphos: period after the DART impact (Thomas et al. 2023); Menoetius: Marchis et al. 2006;
# Dysnomia, Weywot, Vanth: Brown & Butler 2023, Kretlow 2019, Brown et al. 2010; masses where the
# pair's mass ratio is measured (Orcus-Vanth and Patroclus-Menoetius are near-equal binaries).
SMALL_BODY_MOONS = {
    "Dimorphos": ("120065803", "Didymos", 0.473750, 0.0755, 0.15, 4.3e9, "DART impact target (2022)"),
    "Menoetius": ("120000617", "Patroclus", 4.2829, 52.0, 0.047, 5.9e17, "binary companion"),
    "Dysnomia": ("120136199", "Eris", 15.786, 350.0, 0.04, math.nan, "moon of a dwarf planet"),
    "Weywot": ("120050000", "Quaoar", 12.4311, 100.0, 0.04, math.nan, "moon of a trans-Neptunian object"),
    "Vanth": ("120090482", "Orcus", 9.5393, 221.0, 0.08, 8.7e19, "binary companion"),
}
# Primaries whose SBDB elements are of the pair's barycentre, with the primary's own mass.
BARYCENTRIC_PRIMARY_MASS = {"Orcus": 5.45e20, "Patroclus": 7.6e17}

# Rotation periods (hours) of moons that do not keep one face to their planet: Pluto's small
# moons (Weaver et al. 2016), Nereid (Grav et al. 2003). Hyperion tumbles chaotically.
MOON_ROTATION_H = {"Nix": 43.9, "Hydra": 10.3, "Kerberos": 5.31, "Styx": 3.24, "Nereid": 11.52}
CHAOTIC = {"Hyperion"}

def _ecliptic_pole(lon_deg: float, lat_deg: float) -> tuple[float, float]:
    """An ecliptic (J2000) direction as ICRF RA, Dec (deg)."""
    lo, la, eps = math.radians(lon_deg), math.radians(lat_deg), math.radians(23.43928)
    x, y, z = math.cos(la) * math.cos(lo), math.cos(la) * math.sin(lo), math.sin(la)
    y, z = y * math.cos(eps) - z * math.sin(eps), y * math.sin(eps) + z * math.cos(eps)
    return math.degrees(math.atan2(y, x)) % 360.0, math.degrees(math.asin(z))


# Published rotation models of small bodies the PCK lacks: pole RA, Dec (ICRF, deg), rate (deg/d).
# Their prime meridians are the shape models' own (W0 = 0 at J2000 is a placeholder: the rotation
# phase on a given date is not right). Bennu: Nolan et al. 2013 (the radar model's frame); Ryugu:
# Watanabe et al. 2019; Didymos: Naidu et al. 2020; Arrokoth: Spencer et al. 2020.
PUBLISHED_ROTATION = {
    "Bennu": (*_ecliptic_pole(45.0, -88.0), 360.0 * 24.0 / 4.29746),
    "Ryugu": (96.4, -66.4, 360.0 * 24.0 / 7.63262),
    "Didymos": (*_ecliptic_pole(310.0, -84.0), 360.0 * 24.0 / 2.2593),
    "Arrokoth": (317.5, -24.89, 360.0 * 24.0 / 15.9380),
}
# NAIF ids where the PCK uses an older one than the SBDB's.
NAIF_ALIAS = {"Ida": "2431010", "Gaspra": "9511010"}

# Sizes (semi-axes, km) of small moons with no shape model and no PCK radii: Weaver et al. 2016.
SMALL_MOON_AXES = {"Nix": (24.9, 16.6, 15.5), "Hydra": (25.5, 18.1, 15.5), "Kerberos": (9.5, 5.0, 4.5),
                   "Styx": (8.0, 4.5, 4.0)}

# Published sizes where the SBDB has none: radius (km), geometric albedo, mass (kg, NaN if
# unknown). Gonggong: Kiss et al. 2019; Quaoar: Braga-Ribas et al. 2013; Sedna: Pal et al. 2012;
# Orcus: Fornasier et al. 2013; masses from their satellites' orbits.
EXTRA_PHYS = {
    "Gonggong": (615.0, 0.14, 1.75e21),
    "Quaoar": (555.0, 0.11, 1.2e21),
    "Sedna": (498.0, 0.32, math.nan),
    "Orcus": (455.0, 0.23, 6.3e20),
    # Interstellar objects: nucleus sizes are poorly known ('Oumuamua: Jewitt et al. 2017;
    # Borisov: Jewitt et al. 2020; 3I/ATLAS: Jewitt et al. 2025, an upper limit of 2.8 km).
    "1I/'Oumuamua": (0.08, 0.1, math.nan),
    "2I/Borisov": (0.4, 0.04, math.nan),
    "3I/ATLAS": (1.0, 0.04, math.nan),
}
# Radii (km) where the SBDB's is of a pair: Patroclus alone (Lucy, Marchis et al. 2006).
RADIUS_OVERRIDE = {"Patroclus": 56.5}
# Geometric albedos the SBDB lacks (a comet nucleus without one: 0.04).
EXTRA_ALBEDO = {"Didymos": 0.15, "Itokawa": 0.29, "Arrokoth": 0.21, "67P/Churyumov-Gerasimenko": 0.065,
                "81P/Wild 2": 0.059, "103P/Hartley 2": 0.045}
COMET_ALBEDO = 0.04

# IAU WGCCRE rotation (constant terms): pole RA, Dec (ICRF, deg); prime meridian W0 (deg) and
# rate (deg/day), W = W0 + rate * (days since J2000 TDB).
IAU_ROTATION = {
    "Mercury": (281.0103, 61.4155, 329.5988, 6.1385108),
    "Venus": (272.76, 67.16, 160.20, -1.4813688),
    "Earth": (0.00, 90.00, 190.147, 360.9856235),
    "Mars": (317.269202, 54.432516, 176.049863, 350.891982443297),
    "Jupiter": (268.056595, 64.495303, 284.95, 870.5360000),
    "Saturn": (40.589, 83.537, 38.90, 810.7939024),
    "Uranus": (257.311, -15.175, 203.81, -501.1600928),
    "Neptune": (299.36, 43.46, 249.978, 541.1397757),
    "Pluto": (132.993, -6.163, 302.695, 56.3625225),
    "Ceres": (291.418, 66.764, 170.650, 952.1532),
    "Vesta": (309.031, 42.235, 285.39, 1617.3329428),
    "Moon": (269.9949, 66.5392, 38.3213, 13.17635815),
    "Phobos": (317.68, 52.90, 35.06, 1128.8445850),
    "Deimos": (316.65, 53.52, 79.41, 285.1618970),
    "Io": (268.05, 64.50, 200.39, 203.4889538),
    "Europa": (268.08, 64.51, 36.022, 101.3747235),
    "Ganymede": (268.20, 64.57, 44.064, 50.3176081),
    "Callisto": (268.72, 64.83, 259.51, 21.5710715),
    "Mimas": (40.66, 83.52, 333.46, 381.9945550),
    "Enceladus": (40.66, 83.52, 6.32, 262.7318996),
    "Tethys": (40.66, 83.52, 8.95, 190.6979085),
    "Dione": (40.66, 83.52, 357.6, 131.5349316),
    "Rhea": (40.38, 83.55, 235.16, 79.6900478),
    "Titan": (39.4827, 83.4279, 186.5855, 22.5769768),
    "Iapetus": (318.16, 75.03, 355.2, 4.5379572),
    "Miranda": (257.43, -15.08, 30.70, -254.6906892),
    "Ariel": (257.43, -15.10, 156.22, -142.8356681),
    "Umbriel": (257.43, -15.10, 108.05, -86.8688923),
    "Titania": (257.43, -15.10, 77.74, -41.3514316),
    "Oberon": (257.43, -15.10, 6.77, -26.7394932),
    "Triton": (299.36, 41.17, 296.53, -61.2572637),
    "Proteus": (299.27, 42.91, 93.38, 320.7654228),
    # Not IAU: Haumea's spin pole taken as the pole of its ring, which lies in Hi'iaka's orbital
    # plane (Ortiz et al. 2017, Nature 550:219); its prime meridian is unknown (W0 = 0), the rate
    # is from its 3.9154 h light curve.
    "Haumea": (285.1, -10.6, 0.0, 360.0 * 24.0 / 3.9154),
    "Charon": (132.993, -6.163, 122.695, 56.3625225),
}

# Image maps (Solar System Scope file names) and appearance. Atmosphere: rim colour (linear RGB)
# and strength. Saturn's ring texture spans the C ring's inner edge to the F ring.
APPEARANCE = {
    "Mercury": {"texture": "2k_mercury.jpg"},
    "Venus": {"texture": "2k_venus_atmosphere.jpg", "atmo": (1.0, 0.88, 0.62, 0.8)},
    "Earth": {"texture": "2k_earth_daymap.jpg", "night_texture": "2k_earth_nightmap.jpg",
              "cloud_texture": "2k_earth_clouds.jpg", "atmo": (0.30, 0.55, 1.0, 1.0)},
    "Moon": {"texture": "2k_moon.jpg"},
    "Mars": {"texture": "2k_mars.jpg", "atmo": (0.9, 0.62, 0.45, 0.25)},
    "Jupiter": {"texture": "2k_jupiter.jpg", "atmo": (0.95, 0.85, 0.7, 0.3)},
    "Saturn": {"texture": "2k_saturn.jpg", "atmo": (0.95, 0.88, 0.7, 0.3),
               "ring": ("2k_saturn_ring_alpha.png", 74_658.0, 140_220.0)},
    "Uranus": {"texture": "2k_uranus.jpg", "atmo": (0.6, 0.85, 0.95, 0.5)},
    "Neptune": {"texture": "2k_neptune.jpg", "atmo": (0.35, 0.5, 1.0, 0.5)},
    "Titan": {"atmo": (0.9, 0.6, 0.25, 1.0)},
    "Pluto": {"atmo": (0.45, 0.65, 1.0, 0.12)},
}

# Triaxial semi-axes (km) of bodies drawn as ellipsoids, along the body-fixed x (prime
# meridian), y and z (pole) axes: Haumea from the 2017 stellar occultation (Ortiz et al. 2017).
SHAPE = {"Haumea": (1161.0, 852.0, 513.0)}
# Bodies without a shape model drawn as the triaxial ellipsoid of their PCK radii.
PCK_ELLIPSOID = {"Methone", "Pallene", "Anthe", "Aegaeon", "Polydeuces", "Psyche"}

# Mean colours (sRGB) of bodies with no image map: from published colour photometry
# (Eris and Charon grey, Makemake and Sedna red, Haumea white).
MEAN_COLOR = {
    "Titan": (216, 160, 80), "Pluto": (215, 180, 150), "Charon": (180, 175, 170), "Eris": (225, 225, 225),
    "Haumea": (235, 235, 235), "Makemake": (215, 170, 140), "Sedna": (190, 110, 80),
    "Gonggong": (190, 120, 100), "Quaoar": (190, 140, 120), "Orcus": (190, 190, 195),
    "Ceres": (150, 150, 150), "Vesta": (175, 170, 160), "Pallas": (160, 160, 165), "Hygiea": (120, 120, 120),
    "Phobos": (120, 110, 100), "Deimos": (140, 130, 120), "Io": (230, 210, 120), "Europa": (215, 200, 175),
    "Ganymede": (170, 160, 150), "Callisto": (130, 120, 105), "Mimas": (200, 200, 200),
    "Enceladus": (245, 245, 250), "Tethys": (225, 225, 225), "Dione": (210, 210, 210), "Rhea": (200, 200, 200),
    "Iapetus": (150, 130, 110), "Miranda": (190, 190, 190), "Ariel": (200, 200, 200),
    "Umbriel": (130, 130, 130), "Titania": (180, 175, 170), "Oberon": (170, 160, 155),
    "Triton": (220, 205, 200), "Proteus": (110, 110, 110),
    # Small moons: Amalthea is the reddest body known in the inner Solar System; Saturn's small
    # moons are icy, those in the E ring brightest; Phoebe is dark (C-type).
    "Amalthea": (160, 85, 60), "Thebe": (125, 100, 85), "Pan": (210, 200, 185), "Daphnis": (210, 205, 195),
    "Atlas": (210, 200, 185), "Prometheus": (205, 195, 180), "Pandora": (205, 200, 190), "Janus": (205, 200, 190),
    "Epimetheus": (205, 200, 190), "Aegaeon": (200, 200, 200), "Methone": (225, 225, 225), "Anthe": (225, 225, 225),
    "Pallene": (225, 225, 225), "Telesto": (235, 235, 235), "Calypso": (240, 240, 240), "Helene": (240, 240, 240),
    "Polydeuces": (230, 230, 230), "Hyperion": (175, 155, 135), "Phoebe": (75, 72, 70), "Larissa": (100, 100, 100),
    "Nereid": (150, 150, 150), "Nix": (205, 205, 205), "Hydra": (215, 215, 215), "Kerberos": (190, 190, 190),
    "Styx": (200, 200, 200),
    # Asteroids by taxonomic type: S (stony, tan), C and B (carbonaceous, dark), E (bright), M
    # (metallic grey), D and P (trojans: dark, reddish).
    "Eros": (175, 155, 130), "Itokawa": (170, 155, 135), "Ryugu": (52, 52, 52), "Bennu": (60, 60, 62),
    "Didymos": (165, 152, 135), "Dimorphos": (165, 152, 135), "Apophis": (170, 160, 145),
    "Toutatis": (170, 160, 145), "Geographos": (175, 160, 140), "Castalia": (150, 145, 140),
    "Golevka": (150, 145, 140), "Gaspra": (165, 150, 130), "Ida": (160, 150, 135), "Mathilde": (70, 68, 65),
    "Steins": (205, 200, 195), "Lutetia": (150, 145, 140), "Donaldjohanson": (95, 92, 88), "Psyche": (145, 145, 145),
    "Kleopatra": (140, 140, 140), "Eurybates": (75, 72, 70), "Polymele": (95, 82, 72), "Leucus": (100, 85, 72),
    "Orus": (95, 82, 72), "Patroclus": (85, 80, 75), "Menoetius": (85, 80, 75),
    # Centaurs, comet nuclei (among the darkest surfaces known), Kuiper-belt bodies.
    "Chiron": (110, 110, 110), "Chariklo": (95, 85, 78), "1P/Halley": (55, 52, 50), "9P/Tempel 1": (60, 57, 54),
    "81P/Wild 2": (58, 55, 52), "103P/Hartley 2": (55, 52, 50), "67P/Churyumov-Gerasimenko": (58, 55, 52),
    "Arrokoth": (200, 115, 85), "1I/'Oumuamua": (150, 120, 100), "2I/Borisov": (60, 55, 50),
    "3I/ATLAS": (70, 65, 60), "Dysnomia": (60, 60, 60), "Weywot": (100, 95, 90), "Vanth": (120, 115, 110),
}

COLUMNS = ["id", "name", "kind", "category", "parent", "orbit_of", "frame", "ref_pole_ra_deg", "ref_pole_dec_deg", "epoch_jd",
           "a_au", "ecc", "incl_deg", "node_deg", "peri_deg", "mean_anom_deg",
           "a_rate_au_d", "ecc_rate_d", "incl_rate_deg_d", "node_rate_deg_d", "peri_rate_deg_d", "mean_motion_deg_d",
           "libration_period_d", "libration_sin1_deg", "libration_cos1_deg", "libration_sin2_deg", "libration_cos2_deg",
           "libration_sin3_deg", "libration_cos3_deg",
           "radius_km", "eq_radius_km", "shape_a_km", "shape_b_km", "shape_c_km",
           "mass_kg", "albedo", "abs_mag", "rot_period_h",
           "pole_ra_deg", "pole_dec_deg", "w0_deg", "w_rate_deg_d", "synchronous", "rotation_model", "shape_file",
           "color_r", "color_g", "color_b", "texture", "texture_synthetic", "night_texture", "cloud_texture",
           "ring_texture", "ring_inner_km", "ring_outer_km", "atmo_r", "atmo_g", "atmo_b", "atmo_strength",
           "source"]


# ---- parsing ------------------------------------------------------------------------------

def html_tables(page: str) -> list[list[list[str]]]:
    """Every <table> of an HTML page as rows of cell texts."""
    tables = []
    for t in re.findall(r"<table[^>]*>(.*?)</table>", page, re.S):
        rows = []
        for tr in re.findall(r"<tr[^>]*>(.*?)</tr>", t, re.S):
            cells = re.findall(r"<t[dh][^>]*>(.*?)</t[dh]>", tr, re.S)
            rows.append([html.unescape(re.sub(r"\s+", " ", re.sub(r"<[^>]+>", " ", c))).strip() for c in cells])
        tables.append(rows)
    return tables


def _num(cell: str) -> float:
    """First number in a table cell ('2440.53 [ D ] ±0.04' -> 2440.53); NaN if none."""
    m = re.search(r"[-+]?\d+(?:\.\d*)?(?:[eE][-+]?\d+)?", cell.replace("−", "-"))
    return float(m.group()) if m else math.nan


def parse_planet_elements(page: str) -> pd.DataFrame:
    """Table 1 of the JPL approximate-positions page: elements at J2000 and rates per century."""
    pre = re.search(r"<pre>(.*?)</pre>", page, re.S)
    if not pre:
        raise ValueError("no element table on the page")
    lines = [l for l in html.unescape(pre.group(1)).splitlines() if l.strip()]
    rows = []
    for i, line in enumerate(lines):
        name = line[:9].strip()
        if name in ("Mercury", "Venus", "EM Bary", "Mars", "Jupiter", "Saturn", "Uranus", "Neptune"):
            v = [float(x) for x in line[9:].split()]
            r = [float(x) for x in lines[i + 1].split()]
            rows.append({"name": "Earth" if name == "EM Bary" else name,
                         "a": v[0], "e": v[1], "I": v[2], "L": v[3], "varpi": v[4], "Omega": v[5],
                         "a_dot": r[0], "e_dot": r[1], "I_dot": r[2], "L_dot": r[3], "varpi_dot": r[4],
                         "Omega_dot": r[5]})
    if len(rows) != 8:
        raise ValueError(f"expected 8 planets in Table 1, found {len(rows)}")
    return pd.DataFrame(rows)


def parse_sat_elements(page: str) -> pd.DataFrame:
    for t in html_tables(page):
        if t and "Satellite" in t[0] and "P node (yr)" in t[0]:
            df = pd.DataFrame(t[1:], columns=t[0][: len(t[1])] if t[1:] else t[0])
            return df
    raise ValueError("no satellite element table on the page")


def parse_sat_phys(page: str) -> pd.DataFrame:
    for t in html_tables(page):
        if t and t[0][:3] == ["Planet", "Satellite", "Code"]:
            rows = [r for r in t[2:] if len(r) >= 6]
            return pd.DataFrame({"satellite": [r[1] for r in rows], "gm_km3_s2": [_num(r[3]) for r in rows],
                                 "radius_km": [_num(r[4]) for r in rows]})
    raise ValueError("no satellite physical-parameter table on the page")


def parse_planet_phys(page: str) -> pd.DataFrame:
    """Planets and dwarf planets: radii, mass (kg), sidereal rotation (h), V(1,0), albedo."""
    out = []
    for t in html_tables(page):
        if not t or t[0][:2] not in (["Planet", "Equatorial Radius"], ["Dwarf Planet", "Equatorial Radius"]):
            continue
        unit = 1e24 if "24" in t[1][3] else 1e18 if "18" in t[1][3] else math.nan
        for r in t[2:]:
            if len(r) < 9:
                continue
            out.append({"name": r[0], "eq_radius_km": _num(r[1]), "radius_km": _num(r[2]), "mass_kg": _num(r[3]) * unit,
                        "rot_period_h": _num(r[5]) * 24.0, "abs_mag": _num(r[7]), "albedo": _num(r[8])})
    if not out:
        raise ValueError("no planet physical-parameter table on the page")
    return pd.DataFrame(out)


GAUSS_K_DEG = math.degrees(0.01720209895)  # mean motion (deg/day) of a 1 AU orbit about the Sun


def sbdb_elements(js: dict) -> dict:
    """Heliocentric ecliptic J2000 osculating elements and physical data from an SBDB answer.

    For a hyperbolic orbit (e > 1), a is negative and the mean anomaly is the hyperbolic one,
    M = e sinh H - H, growing at n = k / |a|^1.5 from zero at perihelion."""
    orbit = js["orbit"]
    el = {e["name"]: e["value"] for e in orbit["elements"]}
    phys = {p["name"]: p["value"] for p in js.get("phys_par", [])}
    f = lambda d, k: float(d[k]) if d.get(k) not in (None, "") else math.nan  # noqa: E731
    gm = f(phys, "GM")
    out = {"epoch_jd": float(orbit["epoch"]), "a_au": f(el, "a"), "ecc": f(el, "e"), "incl_deg": f(el, "i"),
           "node_deg": f(el, "om"), "peri_deg": f(el, "w"), "mean_anom_deg": f(el, "ma"),
           "mean_motion_deg_d": f(el, "n"), "radius_km": f(phys, "diameter") / 2.0,
           "albedo": f(phys, "albedo"), "abs_mag": f(phys, "H"), "rot_period_h": f(phys, "rot_per"),
           "mass_kg": gm * 1e9 / 6.6743e-11 if not math.isnan(gm) else math.nan}
    if math.isnan(out["mean_motion_deg_d"]) and not math.isnan(out["a_au"]):
        out["mean_motion_deg_d"] = GAUSS_K_DEG / abs(out["a_au"]) ** 1.5
    if math.isnan(out["mean_anom_deg"]) and f(el, "tp") == f(el, "tp"):
        out["mean_anom_deg"] = out["mean_motion_deg_d"] * (out["epoch_jd"] - f(el, "tp"))
    return out


def sbdb_object(js: dict) -> dict:
    """The SBDB's kind (a, c: asteroid, comet), orbit class code and NAIF id of a body. The SBDB
    gives numbered asteroids the newer SPK ids (20000000 + number); the PCK uses the older
    2000000 + number."""
    obj = js.get("object", {})
    spk = str(obj.get("spkid", ""))
    if spk.isdigit() and 20_000_000 <= int(spk) < 20_000_000 + 1_000_000:
        spk = str(2_000_000 + int(spk) - 20_000_000)
    return {"kind": obj.get("kind", ""), "orbit_class": obj.get("orbit_class", {}).get("code", ""), "spkid": spk}


def parse_pck(text: str) -> dict[str, list[float]]:
    """The numeric assignments (NAME = ( values )) of a NAIF text kernel's data blocks. A later
    assignment to a name replaces an earlier one, as in SPICE; non-numeric tokens are skipped."""
    out: dict[str, list[float]] = {}
    for block in re.findall(r"\\begindata(.*?)(?:\\begintext|\Z)", text, re.S):
        for name, body in re.findall(r"(\w+)\s*=\s*\(([^)]*)\)", block):
            vals = []
            for tok in body.replace(",", " ").split():
                try:
                    vals.append(float(tok.replace("D", "E")))
                except ValueError:
                    pass
            out[name] = vals
    return out


def pck_rotation(pck: dict, naif: str) -> tuple[float, float, float, float] | None:
    """Pole RA, Dec, W0 and rate (constant terms) of a body in a PCK, or None."""
    ra, dec, pm = (pck.get(f"BODY{naif}_{k}") for k in ("POLE_RA", "POLE_DEC", "PM"))
    if not ra or not dec or not pm or len(pm) < 2:
        return None
    return ra[0], dec[0], pm[0], pm[1]


def pck_radii(pck: dict, naif: str) -> tuple[float, float, float] | None:
    r = pck.get(f"BODY{naif}_RADII")
    return tuple(r[:3]) if r and len(r) >= 3 else None


# ---- categories -----------------------------------------------------------------------------

def jupiter_mean_longitude(elements: pd.DataFrame, jd: float) -> float:
    """Jupiter's mean longitude (deg, ecliptic J2000) on a date, from the planet table."""
    j = elements[elements["name"] == "Jupiter"].iloc[0]
    return (j.L + j.L_dot * (jd - J2000_JD) / DAYS_PER_CENTURY) % 360.0


def classify(name: str, sbdb_kind: str, orbit_class: str, el: dict, jupiter_lambda: float) -> tuple[str, str]:
    """(kind, dynamical category) of a body orbiting the Sun.

    The SBDB orbit class gives the broad group; the main belt is split at the Kirkwood gaps
    (2.5 and 2.82 AU), Hildas (3:2 resonance with Jupiter) and Cybeles taken from the outer belt;
    trojans placed at L4 or L5 by their mean longitude relative to Jupiter's; trans-Neptunian
    objects sorted by the usual (Gladman-like) boundaries: plutinos (3:2 with Neptune) and twotinos
    (2:1) by semi-major axis, the classical belt (a 40-47.4 AU, e < 0.24; cold if i < 5 deg and
    e < 0.1), the scattered
    disc (perihelion under 40 AU), detached objects and sednoids (perihelion beyond 50 AU)."""
    a, e, i = el["a_au"], el["ecc"], el["incl_deg"]
    q = a * (1 - e) if a > 0 else abs(a) * (e - 1)
    if e >= 1.0 or orbit_class in ("HYP", "HYA"):
        return "interstellar object", "interstellar (hyperbolic orbit)"
    if sbdb_kind.startswith("c"):
        return "comet", {"JFc": "Jupiter-family comet", "JFC": "Jupiter-family comet", "HTC": "Halley-type comet",
                         "ETc": "Encke-type comet", "CTc": "Chiron-type comet"}.get(orbit_class, "long-period comet")
    kind = "dwarf planet" if name in DWARF_PLANETS else "asteroid"
    if orbit_class == "IEO":
        return kind, "near-Earth asteroid (Atira)"
    if orbit_class in ("ATE", "APO", "AMO"):
        return kind, "near-Earth asteroid (" + {"ATE": "Aten", "APO": "Apollo", "AMO": "Amor"}[orbit_class] + ")"
    if orbit_class == "MCA":
        return kind, "Mars-crosser"
    if orbit_class in ("IMB", "MBA", "OMB"):
        if 3.7 <= a <= 4.2:
            return kind, "Hilda (3:2 resonance with Jupiter)"
        if 3.27 <= a < 3.7:
            return kind, "Cybele asteroid"
        zone = "inner" if a < 2.5 else "middle" if a < 2.82 else "outer"
        return kind, f"{zone} main belt"
    if orbit_class == "TJN":
        lam = (el["node_deg"] + el["peri_deg"] + el["mean_anom_deg"]) % 360.0
        ahead = (lam - jupiter_lambda + 180.0) % 360.0 - 180.0
        return kind, "Jupiter trojan (" + ("leading, L4" if ahead > 0 else "trailing, L5") + ")"
    if orbit_class == "CEN":
        return ("centaur" if kind == "asteroid" else kind), "centaur"
    if orbit_class == "TNO" or a > 30.1:
        kind = kind if kind == "dwarf planet" else "trans-Neptunian object"
        if 39.0 <= a <= 40.0:
            return kind, "plutino (3:2 resonance with Neptune)"
        if 47.4 <= a <= 48.4:
            return kind, "twotino (2:1 resonance with Neptune)"
        if q >= 50.0:
            return kind, "sednoid (detached)"
        if 40.0 < a < 47.4 and e < 0.24:
            return kind, "cold classical Kuiper belt" if i < 5.0 and e < 0.1 else "hot classical Kuiper belt"
        if q < 40.0:
            return kind, "scattered disc"
        return kind, "detached"
    return kind, ""


def _epoch_jd(s: str) -> float:
    """'2000-01-01.5' (TDB) -> Julian date."""
    y, m, d = s.split("-")
    y, m, day = int(y), int(m), float(d)
    if m <= 2:
        y, m = y - 1, m + 12
    a = y // 100
    return math.floor(365.25 * (y + 4716)) + math.floor(30.6001 * (m + 1)) + day + 2 - a + a // 4 - 1524.5


def abs_mag_from_size(radius_km: float, albedo: float) -> float:
    """H from diameter and geometric albedo: D = 1329 km / sqrt(p) * 10^(-H/5)."""
    return 5.0 * math.log10(1329.0 / (2.0 * radius_km * math.sqrt(albedo)))


# ---- positions (the engine's model: engine/src/data/SolarSystem.cpp) ------------------------

def _radec_unit(ra_deg: float, dec_deg: float) -> np.ndarray:
    ra, dec = math.radians(ra_deg), math.radians(dec_deg)
    return np.array([math.cos(dec) * math.cos(ra), math.cos(dec) * math.sin(ra), math.sin(dec)])


def plane_to_icrs(row: dict) -> np.ndarray:
    """Rotation from the elements' reference plane to ICRF (columns: node, 90 deg on, pole)."""
    if row["frame"] == "ecliptic":
        c, s_ = math.cos(math.radians(OBLIQUITY_J2000_DEG)), math.sin(math.radians(OBLIQUITY_J2000_DEG))
        return np.array([[1, 0, 0], [0, c, -s_], [0, s_, c]])
    z = _radec_unit(row["ref_pole_ra_deg"], row["ref_pole_dec_deg"])
    ra = math.radians(row["ref_pole_ra_deg"])
    x = np.array([-math.sin(ra), math.cos(ra), 0.0])
    return np.column_stack([x, np.cross(z, x), z])


def libration_deg(row: dict, dt: float) -> float:
    """The periodic term added to the mean anomaly dt days after the epoch (0 if none)."""
    period = row.get("libration_period_d", math.nan)
    if not period or math.isnan(period):
        return 0.0
    w = 2.0 * math.pi * dt / period
    return sum(row[f"libration_sin{k}_deg"] * math.sin(k * w) + row[f"libration_cos{k}_deg"] * math.cos(k * w)
               for k in range(1, LIBRATION_HARMONICS + 1))


def position_icrs(row: dict, jd: float) -> np.ndarray:
    """Position relative to the parent (AU, ICRF) from the row's linear-in-time elements."""
    dt = jd - row["epoch_jd"]
    a = row["a_au"] + row["a_rate_au_d"] * dt
    e = min(max(row["ecc"] + row["ecc_rate_d"] * dt, 0.0), 0.999)
    i = math.radians(row["incl_deg"] + row["incl_rate_deg_d"] * dt)
    node = math.radians(row["node_deg"] + row["node_rate_deg_d"] * dt)
    w = math.radians(row["peri_deg"] + row["peri_rate_deg_d"] * dt)
    M = math.remainder(math.radians(row["mean_anom_deg"] + row["mean_motion_deg_d"] * dt + libration_deg(row, dt)),
                       2 * math.pi)
    E = M if e < 0.8 else math.copysign(math.pi, M)
    for _ in range(30):
        E -= (E - e * math.sin(E) - M) / (1 - e * math.cos(E))
    xp, yp = a * (math.cos(E) - e), a * math.sqrt(1 - e * e) * math.sin(E)
    x1, y1 = math.cos(w) * xp - math.sin(w) * yp, math.sin(w) * xp + math.cos(w) * yp
    p = np.array([math.cos(node) * x1 - math.sin(node) * math.cos(i) * y1,
                  math.sin(node) * x1 + math.cos(node) * math.cos(i) * y1, math.sin(i) * y1])
    return plane_to_icrs(row) @ p


def phase_error_deg(row: dict, jd: float, truth: np.ndarray) -> float:
    """How far ahead of the model the true position is along the orbit (degrees, signed)."""
    m = position_icrs(row, jd)
    h = np.cross(m, position_icrs(row, jd + 1e-3))  # orbit normal, in the direction of motion
    h /= np.linalg.norm(h)
    return math.degrees(math.atan2(float(np.dot(np.cross(m, truth), h)), float(np.dot(m, truth))))


def _arg_of_latitude(row: dict, pos: np.ndarray) -> float:
    """Angle of a position in the row's orbit plane from the ascending node, along the motion."""
    px, py, pz = plane_to_icrs(row).T @ pos
    node, i = math.radians(row["node_deg"]), math.radians(row["incl_deg"])
    x1 = math.cos(node) * px + math.sin(node) * py
    y1 = math.cos(i) * (-math.sin(node) * px + math.cos(node) * py) + math.sin(i) * pz
    return math.atan2(y1, x1)


def refit_moon(row: dict, truth_many, spans: tuple[float, ...] = REFIT_SPANS_D, epoch: float = REFIT_EPOCH_JD) -> dict:
    """Re-anchors a moon's mean elements at an epoch (REFIT_EPOCH_JD, or earlier where
    Horizons' ephemeris of the moon ends sooner) and refines its mean motion.

    truth_many(jds) gives the true planetocentric ICRF positions (AU). The node and periapsis are
    propagated to the new epoch; the orbit plane, eccentricity and periapsis are fitted to the
    truth over one orbit from there. The mean
    anomaly is set so the model matches the truth at the epoch, then the mean motion is corrected
    from the phase error at steadily longer spans back (each step's error is small enough to
    unwrap). spans: the steps back (days). Returns the corrected row.
    """
    r = dict(row)
    truth = lambda jd: truth_many([jd])[0]  # noqa: E731
    t0 = epoch
    dt = t0 - r["epoch_jd"]
    for k, rate in (("node_deg", "node_rate_deg_d"), ("peri_deg", "peri_rate_deg_d"),
                    ("mean_anom_deg", "mean_motion_deg_d")):
        r[k] = (r[k] + r[rate] * dt) % 360.0
    r["epoch_jd"] = t0

    # The orbit plane: its true pole at t0 (from two positions a fraction of an orbit apart), in
    # the reference plane's coordinates. This also settles the sense of motion: the tables give
    # Uranus' moons small inclinations, measured from the pole opposite to the IAU north pole the
    # engine's "equatorial" frame uses, so they come out retrograde (i near 180 deg) here.
    period = 360.0 / (r["mean_motion_deg_d"] + r["peri_rate_deg_d"] + r["node_rate_deg_d"])
    h = np.cross(truth(t0), truth(t0 + period / 8.0))
    hp = plane_to_icrs(r).T @ (h / np.linalg.norm(h))
    incl = math.degrees(math.acos(max(-1.0, min(1.0, float(hp[2])))))
    node = math.degrees(math.atan2(float(hp[0]), float(-hp[1]))) % 360.0
    # Keep the longitude of periapsis (measured in the direction of motion) where it was.
    sense = 1.0 if math.cos(math.radians(incl)) >= 0 else -1.0
    old_sense = 1.0 if math.cos(math.radians(r["incl_deg"])) >= 0 else -1.0
    varpi = r["node_deg"] + old_sense * r["peri_deg"]
    r["incl_deg"], r["node_deg"] = incl, node
    r["peri_deg"] = (sense * (varpi - node)) % 360.0
    # The node regresses about the plane's pole on a prograde orbit, advances on a retrograde one.
    r["node_rate_deg_d"] = -sense * abs(r["node_rate_deg_d"])

    # Eccentricity and periapsis from positions around one orbit: the true argument of latitude
    # u runs ahead of the mean one by the equation of centre, 2e sin(u_mean - omega).
    # Repeated, because the sinusoid's phase is only right once the mean phase c0 is.
    rate = r["mean_motion_deg_d"] + r["peri_rate_deg_d"]
    jds = [t0 + period * k / ECC_FIT_SAMPLES for k in range(ECC_FIT_SAMPLES)]
    u_true = np.array([_arg_of_latitude(r, p) for p in truth_many(jds)])
    u0 = r["mean_anom_deg"] + r["peri_deg"]
    for _ in range(4):
        u_mean = np.radians([u0 + rate * (jd - t0) for jd in jds])
        resid = np.remainder(u_true - u_mean + math.pi, 2 * math.pi) - math.pi
        design = np.column_stack([np.ones_like(u_mean), np.sin(u_mean), np.cos(u_mean)])
        (c0, A, B), *_ = np.linalg.lstsq(design, resid, rcond=None)
        u0 += math.degrees(c0)
    ecc = math.hypot(A, B) / 2.0
    if ecc < 0.2:
        omega = math.degrees(math.atan2(-B, A)) % 360.0
        r["ecc"], r["peri_deg"] = ecc, omega
        r["mean_anom_deg"] = (u0 - omega) % 360.0

    for span in (0.0, *spans):
        if span > 0:
            r["mean_motion_deg_d"] -= phase_error_deg(r, t0 - span, truth(t0 - span)) / span
        r["mean_anom_deg"] = (r["mean_anom_deg"] + phase_error_deg(r, t0, truth(t0))) % 360.0
    return r


def fit_libration(row: dict, truth_many) -> dict:
    """Fits a resonant moon's longitude libration: the phase error of the refitted orbit over
    LIBRATION_SPAN_D before the epoch, as an offset, a rate, and LIBRATION_HARMONICS harmonics of
    one period (searched over LIBRATION_PERIODS_D). The offset and rate correct the mean anomaly
    and mean motion; the harmonics become the libration term. Returns the corrected row."""
    r = dict(row)
    t0 = r["epoch_jd"]
    jds = [float(t) for t in np.arange(t0 - LIBRATION_SPAN_D, t0 + 1e-6, LIBRATION_STEP_D)]
    truth = np.vstack([truth_many(jds[k:k + 50]) for k in range(0, len(jds), 50)])
    d = np.degrees(np.unwrap(np.radians([phase_error_deg(r, jd, p) for jd, p in zip(jds, truth)])))
    x = np.array(jds) - t0
    best = None
    for period in np.arange(LIBRATION_PERIODS_D[0], LIBRATION_PERIODS_D[1], 2.0):
        w = 2.0 * math.pi * x / period
        design = np.column_stack([np.ones_like(x), x] + [f(k * w) for k in range(1, LIBRATION_HARMONICS + 1)
                                                         for f in (np.sin, np.cos)])
        c, *_ = np.linalg.lstsq(design, d, rcond=None)
        rms = float(np.sqrt(np.mean((design @ c - d) ** 2)))
        if best is None or rms < best[0]:
            best = (rms, period, c)
    _, period, c = best
    r["mean_anom_deg"] = (r["mean_anom_deg"] + c[0]) % 360.0
    r["mean_motion_deg_d"] += c[1]
    r["libration_period_d"] = float(period)
    for k in range(1, LIBRATION_HARMONICS + 1):
        r[f"libration_sin{k}_deg"], r[f"libration_cos{k}_deg"] = float(c[2 * k]), float(c[2 * k + 1])
    return r


def horizons_elements(fetch_text, target: str, center: str, jd: float) -> dict:
    """Osculating elements (ecliptic J2000) of target about center's body centre on a date, from
    JPL Horizons, as row fields; None if Horizons has no masses to compute them."""
    res = json.loads(fetch_text(target, center, [jd], "ELEMENTS"))["result"]
    if "$$SOE" not in res:
        return None
    v = [float(x) for x in res.split("$$SOE")[1].split("$$EOE")[0].strip().split(",")[2:14]]
    ec, qr, inc, om, w, tp, n, ma, ta, a, ad, pr = v
    return {"frame": "ecliptic", "ref_pole_ra_deg": math.nan, "ref_pole_dec_deg": math.nan, "epoch_jd": jd,
            "a_au": a, "ecc": ec, "incl_deg": inc, "node_deg": om, "peri_deg": w, "mean_anom_deg": ma,
            "mean_motion_deg_d": n, "a_rate_au_d": 0.0, "ecc_rate_d": 0.0, "incl_rate_deg_d": 0.0,
            "node_rate_deg_d": 0.0, "peri_rate_deg_d": 0.0}


_MONTHS = {m: i + 1 for i, m in enumerate("JAN FEB MAR APR MAY JUN JUL AUG SEP OCT NOV DEC".split())}


def horizons_ephemeris_end(message: str) -> float | None:
    """The JD at which Horizons says a target's ephemeris ends ("No ephemeris for target ... after
    A.D. 2018-JAN-17 ..."), or None."""
    m = re.search(r"No ephemeris for target.*?after A\.D\. (\d{4})-([A-Z]{3})-(\d{2})", message, re.S)
    return _epoch_jd(f"{m.group(1)}-{_MONTHS[m.group(2)]:02d}-{m.group(3)}") if m else None


def horizons_vectors(fetch_text, target: str, center: str, jds: list[float]) -> np.ndarray:
    """Positions of target relative to center's body centre (AU, ICRF) from JPL Horizons."""
    res = json.loads(fetch_text(target, center, jds))["result"]
    if "$$SOE" not in res:
        raise ValueError(f"Horizons gave no vectors for {target} at JD {jds[0]}...: {res[:300]}")
    lines = [ln for ln in res.split("$$SOE")[1].split("$$EOE")[0].strip().splitlines() if ln.strip()]
    out = np.array([[float(v) for v in ln.split(",")[2:5]] for ln in lines])
    if len(out) != len(jds):
        raise ValueError(f"Horizons gave {len(out)} vectors for {target}, asked for {len(jds)}")
    return out


# ---- build ----------------------------------------------------------------------------------

def _row(name: str, kind: str, parent: str, **kw) -> dict:
    r = {c: math.nan for c in COLUMNS}
    r.update({"id": slug(name), "name": name, "kind": kind, "category": "", "parent": parent, "orbit_of": "body",
              "frame": "ecliptic", "synchronous": 0, "rotation_model": "", "shape_file": "", "texture": "",
              "texture_synthetic": 0, "night_texture": "", "cloud_texture": "", "ring_texture": "",
              "ref_pole_ra_deg": math.nan, "ref_pole_dec_deg": math.nan})
    r.update(kw)
    return r


def planets(elements: pd.DataFrame, phys: pd.DataFrame) -> list[dict]:
    rows = []
    for e in elements.itertuples():
        p = phys[phys["name"] == e.name].iloc[0]
        cy = DAYS_PER_CENTURY
        rows.append(_row(
            e.name, "planet", "sun", orbit_of="barycentre" if e.name == "Earth" else "body",
            epoch_jd=J2000_JD, a_au=e.a, ecc=e.e, incl_deg=e.I, node_deg=e.Omega,
            peri_deg=e.varpi - e.Omega, mean_anom_deg=e.L - e.varpi,
            a_rate_au_d=e.a_dot / cy, ecc_rate_d=e.e_dot / cy, incl_rate_deg_d=e.I_dot / cy,
            node_rate_deg_d=e.Omega_dot / cy, peri_rate_deg_d=(e.varpi_dot - e.Omega_dot) / cy,
            mean_motion_deg_d=(e.L_dot - e.varpi_dot) / cy,
            radius_km=p.radius_km, eq_radius_km=p.eq_radius_km, mass_kg=p.mass_kg, albedo=p.albedo,
            abs_mag=p.abs_mag, rot_period_h=p.rot_period_h,
            source="JPL approximate positions (Table 1); JPL planetary physical parameters"))
    return rows


def _plausible_mass(mass_kg: float, radius_km: float) -> float:
    """The mass, or NaN if none (zero) or it implies a density above 6 g/cm^3 (a misread cell)."""
    if math.isnan(mass_kg) or mass_kg <= 0:
        return math.nan
    if math.isnan(radius_km) or radius_km <= 0:
        return mass_kg
    density = mass_kg / (4.0 / 3.0 * math.pi * (radius_km * 1e3) ** 3)
    return mass_kg if density <= 6000.0 else math.nan


def moons(elements: pd.DataFrame, phys: pd.DataFrame, pck: dict) -> list[dict]:
    rows = []
    for name, albedo in MOONS.items():
        hit = elements[elements["Satellite"] == name]
        if hit.empty:
            raise ValueError(f"{name} is not in the satellite element table")
        e = hit.iloc[0]
        code = str(e["Code"]).strip()
        ph = phys[phys["satellite"] == name]
        radius = float(ph["radius_km"].iloc[0]) if not ph.empty else math.nan
        gm = float(ph["gm_km3_s2"].iloc[0]) if not ph.empty else math.nan
        axes = SMALL_MOON_AXES.get(name) or pck_radii(pck, code)
        if name in SMALL_MOON_AXES or (math.isnan(radius) and axes):
            radius = math.prod(axes) ** (1.0 / 3.0)
        period = _num(e["P (days)"])
        incl = _num(e["i (deg)"])
        p_apsis, p_node = _num(e["P apsis (yr)"]), _num(e["P node (yr)"])
        # The node regresses on a prograde orbit (advances on a retrograde one); the argument of
        # periapsis advances. The sidereal period fixes the mean longitude's rate, so the mean
        # anomaly's rate is what is left after the node and periapsis have moved.
        node_rate = -math.copysign(1.0, math.cos(math.radians(incl))) * 360.0 / (p_node * 365.25) if p_node > 0 else 0.0
        peri_rate = 360.0 / (p_apsis * 365.25) if p_apsis > 0 else 0.0
        # Mean elements are referred to the local Laplace plane (its pole given), to the planet's
        # equator (the planet's IAU pole), or to the ecliptic (the Moon). In each case the node
        # is measured from the plane's ascending node on the ICRF equator.
        frame = e["Frame"].lower()
        if frame == "laplace":
            ref_pole = (_num(e["R.A. (deg)"]), _num(e["Dec. (deg)"]))
        elif frame == "equatorial":
            ref_pole = IAU_ROTATION[e["Planet"]][:2]
        else:
            ref_pole = (math.nan, math.nan)
        # Most moons keep one face to their planet; some spin freely, Hyperion tumbles.
        own_spin = name in MOON_ROTATION_H or name in CHAOTIC
        rows.append(_row(
            name, "moon", e["Planet"].lower(), category=MOON_CATEGORY.get(name, ""),
            orbit_of="barycentre" if name in ORBIT_BARYCENTRE else "body",
            frame=frame, ref_pole_ra_deg=ref_pole[0], ref_pole_dec_deg=ref_pole[1],
            epoch_jd=_epoch_jd(e["Epoch (TDB)"]), a_au=_num(e["a (km)"]) / AU_KM, ecc=_num(e["e"]), incl_deg=incl,
            node_deg=_num(e["node (deg)"]), peri_deg=_num(e["ω (deg)"]), mean_anom_deg=_num(e["M (deg)"]),
            a_rate_au_d=0.0, ecc_rate_d=0.0, incl_rate_deg_d=0.0, node_rate_deg_d=node_rate, peri_rate_deg_d=peri_rate,
            mean_motion_deg_d=360.0 / period - node_rate - peri_rate,
            radius_km=radius, mass_kg=_plausible_mass(gm * 1e9 / 6.6743e-11, radius), albedo=albedo,
            abs_mag=abs_mag_from_size(radius, albedo),
            rot_period_h=MOON_ROTATION_H.get(name, math.nan) if own_spin else period * 24.0,
            synchronous=0 if own_spin else 1, _naif=code,
            source="JPL planetary satellite mean elements and physical parameters"))
    return rows


def small_body_moons(fetch_horizons) -> list[dict]:
    """Moons of small bodies: an orbit fitted to JPL Horizons, relative to the primary body.

    Horizons gives these moons' positions about the primary (its id: 9 followed by the moon's
    after its leading 1). The starting orbit is Horizons' osculating one where it knows the masses;
    otherwise (Patroclus-Menoetius) a circular orbit with the published period, whose semi-major
    axis is the mean distance. refit_moon then fits the plane, eccentricity (below 0.2), phase and
    period to Horizons over a year (the DART impact changed Dimorphos' orbit in 2022).
    """
    rows = []
    for name, (tid, primary, period, radius, albedo, mass, category) in SMALL_BODY_MOONS.items():
        center = "9" + tid[1:]
        truth = lambda jds, t=tid, c=center: horizons_vectors(fetch_horizons, t, c, jds)  # noqa: E731
        jds = [REFIT_EPOCH_JD + period * k / ECC_FIT_SAMPLES for k in range(ECC_FIT_SAMPLES)]
        dist = np.linalg.norm(truth(jds), axis=1)
        start = _row(name, "moon", slug(primary), category=category, epoch_jd=REFIT_EPOCH_JD,
                     a_au=float(dist.mean()), ecc=0.0, incl_deg=0.0, node_deg=0.0, peri_deg=0.0, mean_anom_deg=0.0,
                     a_rate_au_d=0.0, ecc_rate_d=0.0, incl_rate_deg_d=0.0, node_rate_deg_d=0.0, peri_rate_deg_d=0.0,
                     mean_motion_deg_d=360.0 / period, radius_km=radius, mass_kg=mass, albedo=albedo,
                     abs_mag=abs_mag_from_size(radius, albedo), rot_period_h=period * 24.0, synchronous=1,
                     source=f"JPL Horizons satellite solution ({tid}): orbit fitted to its positions")
        osc = horizons_elements(fetch_horizons, tid, center, REFIT_EPOCH_JD)
        if osc:
            start.update(osc)
        r = refit_moon(start, truth, spans=SMALL_BODY_MOON_SPANS_D)
        if not osc:
            r["a_au"] = float(dist.mean()) / (1.0 + r["ecc"] ** 2 / 2.0)  # mean distance = a (1 + e^2 / 2)
        r["rot_period_h"] = 360.0 / r["mean_motion_deg_d"] * 24.0
        rows.append(r)
    return rows


def horizons_small_body(des: str, sbdb_kind: str) -> str:
    """The Horizons command for an SBDB designation: a numbered asteroid by number, a comet's
    apparition closest to now, an interstellar object by designation."""
    if des.isdigit():
        return f"{des};"
    return f"DES={des}; CAP;" if sbdb_kind.startswith("c") else f"DES={des};"


def minor_bodies(fetch_sbdb, dwarf_phys: pd.DataFrame, planet_el: pd.DataFrame, fetch_horizons=None) -> list[dict]:
    """Bodies orbiting the Sun, from the SBDB. Osculating elements drift away from their epoch
    (comets most, pushed by Jupiter and their own outgassing), so where the SBDB's epoch is more
    than STALE_EPOCH_D from REFIT_EPOCH_JD, Horizons' osculating elements on REFIT_EPOCH_JD are
    used instead (Pluto keeps the SBDB's: its orbit is the Pluto-Charon barycentre's)."""
    rows = []
    for name, des in MINOR_BODIES.items():
        js = fetch_sbdb(des)
        el, obj = sbdb_elements(js), sbdb_object(js)
        source = f"JPL Small-Body Database ({des})"
        if fetch_horizons and name != "Pluto" and abs(el["epoch_jd"] - REFIT_EPOCH_JD) > STALE_EPOCH_D:
            osc = horizons_elements(fetch_horizons, horizons_small_body(des, obj["kind"]), "10", REFIT_EPOCH_JD)
            if osc and (osc["ecc"] < 1.0) == (el["ecc"] < 1.0):
                if osc["ecc"] >= 1.0:  # the SBDB's hyperbolic mean motion and anomaly, at the new epoch
                    osc["mean_motion_deg_d"] = GAUSS_K_DEG / abs(osc["a_au"]) ** 1.5
                el.update({k: v for k, v in osc.items() if k in el})
                source += "; elements: JPL Horizons, osculating on 2026-01-01"
        p = dwarf_phys[dwarf_phys["name"] == name]
        if not p.empty:  # JPL's dwarf-planet table where it has a value, else SBDB
            p = p.iloc[0]
            for k in ("radius_km", "mass_kg", "albedo", "abs_mag", "rot_period_h"):
                if not math.isnan(p[k]):
                    el[k] = float(p[k])
            if not math.isnan(p["eq_radius_km"]):
                el["eq_radius_km"] = float(p["eq_radius_km"])
        if name in EXTRA_PHYS and math.isnan(el["radius_km"]):
            el["radius_km"], el["albedo"], el["mass_kg"] = EXTRA_PHYS[name]
        el["radius_km"] = RADIUS_OVERRIDE.get(name, el["radius_km"])
        kind, category = classify(name, obj["kind"], obj["orbit_class"], el,
                                  jupiter_mean_longitude(planet_el, el["epoch_jd"]))
        if math.isnan(el["albedo"]):
            el["albedo"] = EXTRA_ALBEDO.get(name, COMET_ALBEDO if kind == "comet" else math.nan)
        if name in BARYCENTRIC_PRIMARY_MASS:
            el["mass_kg"] = BARYCENTRIC_PRIMARY_MASS[name]
        if math.isnan(el["abs_mag"]) and not math.isnan(el["radius_km"]) and not math.isnan(el["albedo"]):
            el["abs_mag"] = abs_mag_from_size(el["radius_km"], el["albedo"])
        barycentric = name == "Pluto" or name in BARYCENTRIC_PRIMARY_MASS
        rows.append(_row(name, kind, "sun", category=category, orbit_of="barycentre" if barycentric else "body",
                         a_rate_au_d=0.0, ecc_rate_d=0.0, incl_rate_deg_d=0.0, node_rate_deg_d=0.0,
                         peri_rate_deg_d=0.0, _naif=NAIF_ALIAS.get(name, obj["spkid"]), source=source, **el))
    return rows


def set_rotation(r: dict, pck: dict) -> None:
    """The rotation model of a body, in order of preference: the IAU's (WGCCRE table, or NAIF's
    PCK), a published pole and period, a synchronous moon (the engine turns it to its planet),
    or the orbit's pole with the light-curve period (approximate: the pole and phase are guesses).
    """
    name = r["name"]
    model = IAU_ROTATION.get(name) or pck_rotation(pck, r.get("_naif", ""))
    if model:
        r["pole_ra_deg"], r["pole_dec_deg"], r["w0_deg"], r["w_rate_deg_d"] = model
        r["synchronous"], r["rotation_model"] = 0, "IAU" if name in IAU_ROTATION else "IAU (NAIF PCK)"
    elif name in PUBLISHED_ROTATION:
        r["pole_ra_deg"], r["pole_dec_deg"], r["w_rate_deg_d"] = PUBLISHED_ROTATION[name]
        r["w0_deg"], r["rotation_model"] = 0.0, "published pole and period"
    elif name in CHAOTIC:
        r["w_rate_deg_d"], r["rotation_model"] = 0.0, "chaotic"
    elif r["synchronous"]:
        r["rotation_model"] = "synchronous"
    elif not math.isnan(r["rot_period_h"]) and r["rot_period_h"] > 0:
        r["w_rate_deg_d"], r["rotation_model"] = 360.0 * 24.0 / r["rot_period_h"], "approximate"
    else:
        r["w_rate_deg_d"], r["rotation_model"] = 0.0, "unknown"


def set_shape(r: dict, pck: dict, shape_raw: Path, shape_out: Path, refetch: bool) -> None:
    """A shape model's mesh where one exists (and its volume-equivalent radius); otherwise the
    published triaxial ellipsoid of a small moon or asteroid, if its axes differ."""
    name = r["name"]
    if name in SHAPES:
        file, st = build_shape(name, shape_raw, shape_out, refetch)
        r["shape_file"] = file
        r["radius_km"] = st["radius_km"]
        r["shape_a_km"], r["shape_b_km"], r["shape_c_km"] = st["shape_a_km"], st["shape_b_km"], st["shape_c_km"]
        r["source"] += "; shape model: " + SHAPES[name].credit
        return
    axes = SHAPE.get(name) or SMALL_MOON_AXES.get(name)
    if not axes and name in PCK_ELLIPSOID:
        axes = pck_radii(pck, r.get("_naif", ""))
    if axes and max(axes) - min(axes) > 1e-6:
        r["shape_a_km"], r["shape_b_km"], r["shape_c_km"] = axes


def _mean_color(path: Path) -> tuple[int, int, int]:
    """Mean sRGB colour of an image map, weighted by area on the sphere (cos latitude)."""
    from PIL import Image

    im = Image.open(path).convert("RGB").resize((256, 128))
    a = np.asarray(im, dtype=np.float64) / 255.0
    lin = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
    w = np.cos(np.radians(90.0 - (np.arange(128) + 0.5) * 180.0 / 128.0))[:, None, None]
    m = (lin * w).sum(axis=(0, 1)) / (w.sum() * 256)
    srgb = np.where(m <= 0.0031308, m * 12.92, 1.055 * m ** (1 / 2.4) - 0.055)
    return tuple(int(round(float(c) * 255)) for c in srgb)


def build(build_dir: Path, refetch: bool = False) -> tuple[pd.DataFrame, dict]:
    raw = raw_dir("solar")
    page = lambda url, name: cached(raw / name, lambda: get(url, timeout=120, allow_html=True), refetch).read_text()  # noqa: E731

    planet_el = parse_planet_elements(page(PLANET_ELEMENTS_URL, "approx_pos.html"))
    planet_phys = parse_planet_phys(page(PLANET_PHYS_URL, "planet_phys.html"))
    sat_el = parse_sat_elements(page(SAT_ELEMENTS_URL, "sat_elements.html"))
    sat_phys = parse_sat_phys(page(SAT_PHYS_URL, "sat_phys.html"))
    pck = parse_pck(cached(raw / "pck00011.tpc", lambda: get(PCK_URL, timeout=120), refetch).read_text())

    def fetch_sbdb(des: str) -> dict:
        path = cached(raw / f"sbdb_{des}_full.json",
                      lambda: get(SBDB_API, {"sstr": des, "phys-par": "1", "full-prec": "1"}, timeout=120), refetch)
        return json.loads(path.read_text())

    def fetch_horizons(target: str, center: str, jds: list[float], ephem: str = "VECTORS") -> str:
        tlist = " ".join(f"'{jd:.6f}'" for jd in jds)
        q = {"format": "json", "COMMAND": f"'{target}'", "EPHEM_TYPE": ephem, "CENTER": f"'500@{center}'",
             "REF_SYSTEM": "ICRF", "OUT_UNITS": "AU-D", "CSV_FORMAT": "YES", "TLIST": tlist, "TLIST_TYPE": "JD",
             "TIME_TYPE": "TDB", "OBJ_DATA": "NO"}
        q.update({"REF_PLANE": "FRAME", "VEC_TABLE": "1"} if ephem == "VECTORS" else {"REF_PLANE": "ECLIPTIC"})
        key = f"{jds[0]:.4f}" + (f"_{len(jds)}_{jds[-1]:.4f}" if len(jds) > 1 else "")
        safe = re.sub(r"[^A-Za-z0-9]+", "_", target).strip("_")
        name = f"horizons_{safe}_{center}_{key}" + ("" if ephem == "VECTORS" else "_elements") + ".json"
        return cached(raw / "horizons" / name, lambda: get(HORIZONS_API, q, timeout=120), refetch).read_text()

    (raw / "horizons").mkdir(exist_ok=True)
    moon_rows = []
    for r in moons(sat_el, sat_phys, pck):
        parent = r["parent"].capitalize()
        target = r["_naif"]
        center = HORIZONS_BARYCENTRE[parent] if r["orbit_of"] == "barycentre" else HORIZONS_ID[parent]
        truth = lambda jds, t=target, c=center: horizons_vectors(fetch_horizons, t, c, jds)  # noqa: E731
        if r["name"] in OSCULATING:
            r.update(horizons_elements(fetch_horizons, target, center, REFIT_EPOCH_JD))
            r["source"] += "; osculating elements from JPL Horizons"
            moon_rows.append(r)
            continue
        try:
            fitted = refit_moon(r, truth)
        except ValueError as ex:
            # Some small moons' ephemerides end with the mission that tracked them (Cassini):
            # fit them a month before the end and carry the fitted motion forward.
            end = horizons_ephemeris_end(str(ex))
            if end is None:
                raise
            fitted = refit_moon(r, truth, epoch=math.floor(end) - 30.5)
        fitted["source"] += "; plane, eccentricity, phase and mean motion fitted to JPL Horizons"
        if r["name"] in LIBRATING:
            fitted = fit_libration(fitted, truth)
            fitted["source"] += ", with its libration"
        moon_rows.append(fitted)
    rows = (planets(planet_el, planet_phys) + minor_bodies(fetch_sbdb, planet_phys, planet_el, fetch_horizons) + moon_rows
            + small_body_moons(fetch_horizons))

    # Orientation and shape.
    shape_raw = raw_dir("solar/shapes")
    shape_out = build_dir / "shapes"
    shape_out.mkdir(exist_ok=True)
    for r in rows:
        set_rotation(r, pck)
        set_shape(r, pck, shape_raw, shape_out, refetch)

    # Image maps, copied into the build; mean colours from the maps where there is one.
    tex_raw = raw_dir("solar/textures")
    tex_out = build_dir / "textures"
    tex_out.mkdir(exist_ok=True)
    maps_raw = raw_dir("solar/maps")
    for r in rows:
        look = APPEARANCE.get(r["name"], {})
        for key in ("texture", "night_texture", "cloud_texture"):
            if look.get(key):
                r[key] = _copy_texture(look[key], tex_raw, tex_out, refetch)
        if not r["texture"] and r["name"] in MOON_MAPS:
            r["texture"] = build_map(r["name"], maps_raw, tex_out, MEAN_COLOR[r["name"]], refetch)
            r["source"] += "; image map: " + MOON_MAPS[r["name"]].credit
        if "ring" in look:
            name, inner, outer = look["ring"]
            r["ring_texture"] = _copy_texture(name, tex_raw, tex_out, refetch)
            r["ring_inner_km"], r["ring_outer_km"] = inner, outer
        if "atmo" in look:
            r["atmo_r"], r["atmo_g"], r["atmo_b"], r["atmo_strength"] = look["atmo"]
    # Illustrative surfaces for the trans-Neptunian dwarf planets (no images exist).
    synth = build_synthetic_maps([r["name"] for r in rows if not r["texture"]], maps_raw, tex_out, MEAN_COLOR, refetch)
    for r in rows:
        if r["name"] in synth:
            r["texture"], r["texture_synthetic"] = synth[r["name"]], 1
            r["source"] += "; " + SYNTH_CREDIT
        color = _mean_color(tex_out / r["texture"]) if r["texture"] else MEAN_COLOR.get(r["name"], (180, 180, 180))
        r["color_r"], r["color_g"], r["color_b"] = color

    df = pd.DataFrame(rows, columns=COLUMNS)
    kinds = df["kind"].value_counts()
    stats = {"bodies": int(len(df)), **{k.replace(" ", "_") + "s": int(v) for k, v in kinds.items()},
             "with_image_map": int(((df["texture"] != "") & (df["texture_synthetic"] == 0)).sum()),
             "with_illustrative_map": int((df["texture_synthetic"] == 1).sum()),
             "with_shape_model": int((df["shape_file"] != "").sum()),
             "with_ellipsoid": int(((df["shape_file"] == "") & df["shape_a_km"].notna()).sum())}
    return df, stats


def _copy_texture(name: str, raw: Path, out: Path, refetch: bool) -> str:
    src = cached(raw / name, lambda: get(TEXTURE_URL + name, timeout=300), refetch)
    shutil.copyfile(src, out / name)
    return name


__all__ = ["build", "ATTRIBUTION", "parse_planet_elements", "parse_sat_elements", "parse_sat_phys",
           "parse_planet_phys", "sbdb_elements", "html_tables"]
