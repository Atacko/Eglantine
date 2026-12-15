#!/usr/bin/env python3

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

"""Calibrate and exercise the Mario Kart World Time Trials course map.

Run against a game already sitting on the course map (the debug server address
comes from EDEN_NX2_DEBUG_SERVER):

  python3 -I tools/nx2/mkw_courses.py --address 127.0.0.1:6545 --scan \\
      --suite tools/nx2/benchmarks/mario-kart-world.json \\
      --out tools/nx2/benchmarks/mkw-course-map.json
  python3 -I tools/nx2/mkw_courses.py --address 127.0.0.1:6545 \\
      --select "Rainbow Road"
"""

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from debug_mcp import Emulator, EmulatorError
import benchmark_mkw as mkw


def suite_names(path):
    suite = json.loads(Path(path).read_text())
    names = []
    for case in suite["cases"]:
        scene = case.get("expected_scene")
        if scene and scene not in names:
            names.append(scene)
    return names


def probe(client, names, found, verbose):
    png = mkw.screenshot(client)
    ring = mkw.find_ring(png)
    if ring is None:
        return None
    name = mkw.read_course(png, ring, names)
    if name is not None and name not in found:
        found[name] = [round(ring[0] / 1280, 5), round(ring[1] / 720, 5)]
        print(f"  {name:32} {found[name]}", flush=True)
    elif verbose and name is None and mkw.card_whiteness(png, ring) > 0.55:
        print("  card without a matched name near", ring[:2], flush=True)
    return ring


def scan(client, names, step_frames=6):
    mkw.normalize(client)
    found = {}
    direction = 1
    rows = 0
    while True:
        rows += 1
        while True:
            ring = probe(client, names, found, verbose=False)
            mkw.stick(client, direction, 0, step_frames)
            following = mkw.find_ring(mkw.screenshot(client))
            if ring and following and abs(following[0] - ring[0]) < 5:
                break
        before = mkw.find_ring(mkw.screenshot(client))
        mkw.stick(client, 0, 1, 12)
        after = mkw.find_ring(mkw.screenshot(client))
        if before and after and abs(after[1] - before[1]) < 5:
            break
        direction = -direction
        print(f"  row {rows}: {len(found)} courses", flush=True)
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--address", required=True)
    parser.add_argument("--suite", default=str(Path(__file__).resolve().parent
                                              / "benchmarks/mario-kart-world.json"))
    parser.add_argument("--out", default=str(Path(__file__).resolve().parent
                                             / "benchmarks/mkw-course-map.json"))
    parser.add_argument("--scan", action="store_true")
    parser.add_argument("--select", metavar="COURSE")
    parser.add_argument("--timeout", type=int, default=1800)
    args = parser.parse_args()

    client = Emulator(args.address)
    try:
        status = client.call("status", {}, 5)
        if not status.get("title") or "Mario Kart" not in status.get("title", ""):
            raise SystemExit(f"not Mario Kart World: {status.get('title')!r}")
        names = suite_names(args.suite)
        if args.scan:
            deadline = time.monotonic() + args.timeout
            found = mkw.scan(client, names)
            table = {"screen": [1280, 720], "courses": dict(sorted(found.items()))}
            path = Path(args.out)
            path.write_text(json.dumps(table, indent=2) + "\n")
            missing = [name for name in names if name not in found]
            print(f"wrote {path} with {len(found)} courses; missing {len(missing)}")
            for name in missing:
                print("  missing:", name)
        elif args.select:
            table = json.loads(Path(args.out).read_text())
            target = table["courses"].get(args.select)
            if target is None:
                raise SystemExit(f"{args.select!r} is not in {args.out}")
            point = (target[0] * 1280, target[1] * 720)
            mkw.normalize(client)
            if not mkw.hover_course(client, point, args.select, names):
                raise SystemExit(f"could not hover {args.select!r}")
            png = mkw.screenshot(client)
            ring = mkw.find_ring(png)
            print(f"hovered {args.select!r} at {ring[:2]}; card:",
                  mkw.read_course(png, ring, names))
        else:
            raise SystemExit("choose --scan or --select")
    finally:
        client.close()


if __name__ == "__main__":
    main()
