#!/usr/bin/env python3
"""Compares the engine's Solar System ephemeris with JPL Horizons.

Runs build/ephem_dump for a date and asks Horizons for the same bodies' heliocentric ICRF
vectors. Prints, for each body, the position error and what it means on screen:
  planets and minor bodies: the error as seen from Earth (arcminutes);
  moons: the error relative to their planet, in degrees along the orbit.

    tools/ephem_check.py                  # today
    tools/ephem_check.py --jd 2460000.5

Uses the network (ssd.jpl.nasa.gov). Run it with the pipeline's Python (pipeline/.venv) if the
system Python's certificates reject JPL; it uses truststore when it is installed.
"""

import argparse
import json
import math
import os
import ssl
import subprocess
import sys
import time
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
DUMP = os.path.join(HERE, "..", "build", "ephem_dump")
BUILD = os.path.join(HERE, "..", "..", "data", "build", "hyg41")
API = "https://ssd.jpl.nasa.gov/api/horizons.api"

# Horizons command for each body id in solar_system.tsv.
HORIZONS = {
    "mercury": "199", "venus": "299", "earth": "399", "mars": "499", "jupiter": "599", "saturn": "699",
    "uranus": "799", "neptune": "899", "pluto": "999",
    "ceres": "1;", "eris": "136199;", "haumea": "136108;", "makemake": "136472;", "vesta": "4;",
    "pallas": "2;", "hygiea": "10;", "gonggong": "225088;", "quaoar": "50000;", "sedna": "90377;",
    "orcus": "90482;",
    "moon": "301", "phobos": "401", "deimos": "402", "io": "501", "europa": "502", "ganymede": "503",
    "callisto": "504", "mimas": "601", "enceladus": "602", "tethys": "603", "dione": "604", "rhea": "605",
    "titan": "606", "iapetus": "608", "miranda": "705", "ariel": "701", "umbriel": "702", "titania": "703",
    "oberon": "704", "triton": "801", "proteus": "808", "charon": "901",
}
# Moons added later: their NAIF codes (the satellite tables' codes). Small bodies orbiting the Sun
# and moons of small bodies are found from their rows' sources (SBDB designation, Horizons id).
HORIZONS.update({
    "amalthea": "505", "thebe": "514", "pan": "618", "daphnis": "635", "atlas": "615", "prometheus": "616",
    "pandora": "617", "janus": "610", "epimetheus": "611", "aegaeon": "653", "methone": "632", "anthe": "649",
    "pallene": "633", "telesto": "613", "calypso": "614", "helene": "612", "polydeuces": "634",
    "hyperion": "607", "phoebe": "609", "larissa": "807", "nereid": "802", "nix": "902", "hydra": "903",
    "kerberos": "904", "styx": "905",
})
PARENT = {"moon": "earth", "phobos": "mars", "deimos": "mars", "io": "jupiter", "europa": "jupiter",
          "ganymede": "jupiter", "callisto": "jupiter", "mimas": "saturn", "enceladus": "saturn",
          "tethys": "saturn", "dione": "saturn", "rhea": "saturn", "titan": "saturn", "iapetus": "saturn",
          "miranda": "uranus", "ariel": "uranus", "umbriel": "uranus", "titania": "uranus", "oberon": "uranus",
          "triton": "neptune", "proteus": "neptune", "charon": "pluto"}


def from_table(build):
    """Horizons commands and parents of the rows the tables above do not name."""
    import csv
    import re

    with open(os.path.join(build, "solar_system.tsv"), newline="") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            bid, src = row["id"], row["source"]
            if row["parent"] != "sun":
                PARENT.setdefault(bid, row["parent"])
            if bid in HORIZONS:
                continue
            m = re.search(r"Small-Body Database \(([^)]+)\)", src)
            if m:  # numbered asteroids by number; comets and interstellar objects by designation
                des = m.group(1)
                HORIZONS[bid] = f"{des};" if des.isdigit() else f"DES={des}; CAP;"
            m = re.search(r"satellite solution \((\d+)\)", src)
            if m:
                HORIZONS[bid] = m.group(1)


def ssl_context():
    try:
        import truststore
        return truststore.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    except ImportError:
        return ssl.create_default_context()


def horizons(command, jd, ctx, center="500@10"):
    q = {"format": "json", "COMMAND": f"'{command}'", "EPHEM_TYPE": "VECTORS", "CENTER": f"'{center}'",
         "REF_PLANE": "FRAME", "REF_SYSTEM": "ICRF", "OUT_UNITS": "AU-D", "VEC_TABLE": "1", "CSV_FORMAT": "YES",
         "TLIST": f"'{jd}'", "TLIST_TYPE": "JD", "TIME_TYPE": "TDB"}
    url = API + "?" + urllib.parse.urlencode(q)
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=60, context=ctx) as r:
                res = json.load(r)["result"]
            break
        except OSError:
            if attempt == 2:
                raise
            time.sleep(2)
    body = res.split("$$SOE")[1].split("$$EOE")[0].strip().split(",")
    return [float(body[2]), float(body[3]), float(body[4])]


def sub(a, b):
    return [x - y for x, y in zip(a, b)]


def norm(a):
    return math.sqrt(sum(x * x for x in a))


def angle_deg(a, b):
    c = sum(x * y for x, y in zip(a, b)) / (norm(a) * norm(b))
    return math.degrees(math.acos(max(-1.0, min(1.0, c))))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--jd", type=float, default=2440587.5 + time.time() / 86400.0)
    ap.add_argument("--build", default=BUILD)
    a = ap.parse_args()
    from_table(a.build)

    out = subprocess.run([DUMP, a.build, f"{a.jd:.6f}"], check=True, capture_output=True, text=True).stdout
    eng = {ln.split("\t")[0]: [float(v) for v in ln.split("\t")[1:4]] for ln in out.strip().splitlines()}
    ctx = ssl_context()
    ref = {}
    for bid in eng:
        if bid in HORIZONS:
            try:
                ref[bid] = horizons(HORIZONS[bid], a.jd, ctx)
            except (IndexError, ValueError):  # no ephemeris on this date (Daphnis after Cassini)
                print(f"{bid}: Horizons has no position", file=sys.stderr)

    earth_e, earth_h = eng["earth"], ref["earth"]
    print(f"JD {a.jd:.4f}")
    print(f"{'body':<26} {'error km':>12}  on screen")
    for bid, e in eng.items():
        if bid not in ref:
            continue
        h = ref[bid]
        err_km = norm(sub(e, h)) * 149597870.7
        cmd = HORIZONS[bid]
        if len(cmd) == 9 and cmd.startswith("120"):
            # A moon of a small body: Horizons' primary and satellite solutions differ, so
            # compare with its position about the primary body itself (id 9 + the moon's after 1).
            rel = horizons(cmd, a.jd, ctx, "500@9" + cmd[1:])
            note = f"{angle_deg(sub(e, eng[PARENT[bid]]), rel):8.3f} deg along the orbit (about the primary)"
        elif bid in PARENT and PARENT[bid] in ref:
            p = PARENT[bid]
            note = f"{angle_deg(sub(e, eng[p]), sub(h, ref[p])):8.3f} deg along the orbit"
        elif bid == "earth":
            note = ""
        else:
            note = f"{angle_deg(sub(e, earth_e), sub(h, earth_h)) * 60:8.2f} arcmin from Earth"
        print(f"{bid:<26} {err_km:>12.0f}  {note}")


if __name__ == "__main__":
    sys.exit(main())
