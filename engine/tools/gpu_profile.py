#!/usr/bin/env python3
"""GPU time per render pass, from an Instruments Metal System Trace.

Records a trace of the engine (xctrace, the Metal System Trace template), exports the GPU
intervals and prints the mean GPU time per frame of each labelled render pass, split into its
vertex and fragment stages. Pass labels come from rhi::RenderPassDesc::label.

    tools/gpu_profile.py -- --view sun --frames 300
    tools/gpu_profile.py --seconds 10 --keep trace.trace -- --goto Betelgeuse --frames 400
    tools/gpu_profile.py --binary /tmp/old/stellar -- --view sun   # an older build (keep its shaders.metallib beside it)

Needs Xcode (xcrun xctrace). The first --skip seconds of GPU work (startup) are ignored. The
stages of one pass overlap on a tile-based GPU, so vertex + fragment can exceed the pass's
wall time; the engine's SC_FRAME_LOG gpu_ms column is the whole frame's GPU time.
"""

import argparse
import collections
import os
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.join(HERE, "..", "build", "stellar")


def record(trace, seconds, app_args, binary=ENGINE):
    cmd = ["xcrun", "xctrace", "record", "--template", "Metal System Trace", "--time-limit", f"{seconds:g}s",
           "--output", trace, "--launch", "--", os.path.abspath(binary), *app_args]
    r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    # xctrace exits non-zero when the app quits before the time limit (--frames); the trace is fine.
    if r.returncode != 0 and not os.path.exists(trace):
        sys.exit(f"xctrace record failed ({r.returncode})")


def export(trace, xml_path):
    xpath = '/trace-toc/run[@number="1"]/data/table[@schema="metal-gpu-intervals"]'
    with open(xml_path, "wb") as out:
        subprocess.run(["xcrun", "xctrace", "export", "--input", trace, "--xpath", xpath], check=True, stdout=out,
                       stderr=subprocess.DEVNULL)


def intervals(xml_path, process_name):
    """Yields (start_ns, duration_ns, channel, pass_label) for the process's GPU intervals."""
    seen = {}  # xctrace writes each value once with id=, then refers back with ref=

    def value(el):
        if "ref" in el.attrib:
            return seen.get(el.attrib["ref"], el)
        if "id" in el.attrib:
            seen[el.attrib["id"]] = el
        for child in el.iter():  # register nested ids too
            if child is not el and "id" in child.attrib:
                seen[child.attrib["id"]] = child
        return el

    for _, row in ET.iterparse(xml_path, events=("end",)):
        if row.tag != "row":
            continue
        cols = [value(c) for c in row]
        row.clear()
        if len(cols) < 11:
            continue
        process = cols[10].attrib.get("fmt", "")
        if not process.startswith(process_name):
            continue
        label = cols[6].attrib.get("fmt", "")
        if ":" in label:  # "Command Buffer 0:tonemap      ( stellar (123) )  0x..."
            label = label.split(":", 1)[1].split("  ")[0].strip()
        try:
            yield int(cols[0].text), int(cols[1].text), cols[2].attrib.get("fmt", cols[2].text or ""), label
        except (TypeError, ValueError):
            continue


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seconds", type=float, default=8.0, help="recording time limit")
    ap.add_argument("--skip", type=float, default=1.5, help="ignore this many seconds of startup")
    ap.add_argument("--keep", help="save the .trace here (open it in Instruments)")
    ap.add_argument("--binary", default=ENGINE, help="engine executable (default: build/stellar), e.g. an older build to compare")
    ap.add_argument("app_args", nargs=argparse.REMAINDER, help="-- then arguments for stellar")
    a = ap.parse_args()
    app_args = a.app_args[1:] if a.app_args[:1] == ["--"] else a.app_args

    with tempfile.TemporaryDirectory() as tmp:
        trace = a.keep or os.path.join(tmp, "run.trace")
        record(trace, a.seconds, app_args, a.binary)
        xml_path = os.path.join(tmp, "gpu.xml")
        export(trace, xml_path)
        rows = list(intervals(xml_path, "stellar"))
    if not rows:
        sys.exit("no GPU intervals for stellar in the trace")

    t0 = min(r[0] for r in rows) + int(a.skip * 1e9)
    rows = [r for r in rows if r[0] >= t0]
    frames = max(1, sum(1 for r in rows if r[3] == "tonemap" and r[2] == "Fragment"))
    per = collections.defaultdict(lambda: collections.defaultdict(int))
    for _, dur, channel, label in rows:
        per[label or "(unlabelled)"][channel] += dur
    channels = sorted({c for p in per.values() for c in p})
    print(f"{frames} frames; mean GPU ms per frame")
    print(f"{'pass':<22}" + "".join(f"{c:>12}" for c in channels))
    for label, ch in sorted(per.items(), key=lambda kv: -sum(kv[1].values())):
        print(f"{label:<22}" + "".join(f"{ch.get(c, 0) / frames / 1e6:>12.3f}" for c in channels))


if __name__ == "__main__":
    main()
