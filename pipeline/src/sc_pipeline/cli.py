"""Command line: sc-pipeline build hyg41 | sc-pipeline enrich [build dir] | sc-pipeline star-tree [build dir]
| sc-pipeline info <build dir>"""

import argparse
import json
from pathlib import Path

import pandas as pd

from . import data_dir, preview
from .export import export, read_scst
from .sources import SOURCES


def cmd_build(args) -> None:
    src = SOURCES[args.source]
    src.fetch(force=args.refetch)
    table = src.load()
    out = Path(args.out) if args.out else data_dir() / "build" / args.source
    manifest = export(table, out, sources=[src.NAME], attribution=[src.ATTRIBUTION],
                      max_dist_pc=args.max_dist)
    print(json.dumps(manifest["counts"], indent=2))
    if not args.no_preview:
        preview.sky_map(table, out / "preview_sky.png")
        preview.neighbourhood(table, out / "preview_neighbourhood.png")
    print(f"built {out}")


def cmd_info(args) -> None:
    d = Path(args.build_dir)
    print((d / "manifest.json").read_text())
    rec = read_scst(d / "stars.scst")
    table = pd.read_parquet(d / "stars.parquet")
    print(f"stars.scst: {len(rec):,} records; parquet: {len(table):,} rows")
    print("10 most luminous:")
    labels = {e["index"]: e for e in json.loads((d / "labels.json").read_text())}
    for i in range(min(10, len(rec))):
        e = labels.get(i, {})
        print(f"  #{i:<3} M={rec['abs_mag'][i]:6.2f}  {e.get('name') or e.get('designation') or '?'}")


def cmd_enrich(args) -> None:
    from . import enrich

    d = Path(args.build_dir) if args.build_dir else data_dir() / "build" / "hyg41"
    only = [s.strip() for s in args.only.split(",")] if args.only else None
    if only and (bad := set(only) - set(enrich.STAGES)):
        raise SystemExit(f"unknown stage(s): {', '.join(sorted(bad))}; choose from {', '.join(enrich.STAGES)}")
    report = enrich.run(d, refetch=args.refetch, only=only, include_eu=not args.no_eu)
    print(json.dumps(report, indent=2, default=str))


def cmd_star_tree(args) -> None:
    from .enrich import dr4_tree

    d = Path(args.build_dir) if args.build_dir else data_dir() / "build" / "hyg41"
    stats = dr4_tree.build(d, refetch=args.refetch, limit=args.limit)
    print(json.dumps(stats, indent=2))


def main(argv=None) -> None:
    p = argparse.ArgumentParser(prog="sc-pipeline", description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)

    b = sub.add_parser("build", help="fetch a catalog and export an engine build")
    b.add_argument("source", choices=sorted(SOURCES))
    b.add_argument("--out", help="output directory (default: data/build/<source>)")
    b.add_argument("--max-dist", type=float, help="only export stars within this many parsecs")
    b.add_argument("--refetch", action="store_true", help="re-download the raw catalog")
    b.add_argument("--no-preview", action="store_true")
    b.set_defaults(func=cmd_build)

    e = sub.add_parser("enrich", help="add SIMBAD, exoplanet and double-star metadata to a build")
    e.add_argument("build_dir", nargs="?", help="build directory (default: data/build/hyg41)")
    e.add_argument("--only", help="comma-separated stages: simbad,planets,doubles,solar,blackholes,gaia,nebulae,sky (default: all)")
    e.add_argument("--refetch", action="store_true", help="download the archive data again")
    e.add_argument("--no-eu", action="store_true", help="skip exoplanet.eu (its export is slow)")
    e.set_defaults(func=cmd_enrich)

    t = sub.add_parser("star-tree", help="Gaia DR4's two billion stars as a streamable octree (about 116 GB "
                       "downloaded, 100 GB of disk while building, 16 GB written)")
    t.add_argument("build_dir", nargs="?", help="build directory (default: data/build/hyg41)")
    t.add_argument("--refetch", action="store_true", help="download the archive data again")
    t.add_argument("--limit", type=int, help="only the first N of DR4's 2,813 files (testing)")
    t.set_defaults(func=cmd_star_tree)

    i = sub.add_parser("info", help="summarise a build directory")
    i.add_argument("build_dir")
    i.set_defaults(func=cmd_info)

    args = p.parse_args(argv)
    args.func(args)


if __name__ == "__main__":
    main()
