#!/usr/bin/env python3
"""Every instance copy a recording builds: each rebuild_region's build_area, as rectangles.

    tools/rsprox/rsprox_builds.py 4368                   # every build in the session
    tools/rsprox/rsprox_builds.py 4368 --from 700 --to 800
    tools/rsprox/rsprox_builds.py 4368 4336 --square 47_54

The default transcript hides rebuild_region, so this reads the every-filter transcript
(`rsprox_index.py get <id> --wire`). Per build it prints the tick, then one row per
(source level -> destination level, rotation) group of zones: the source zone rectangle
(tiles and the offset from its map square's south-west corner), the destination zone
rectangle inside Jagex's copy, and, when the group is a whole rectangle, the RuneScript line
that builds it. For a one-square build that line keeps each zone at its place in the square
(our scripts address copy tiles as offsets from the square's south-west tile); a build from
several squares keeps Jagex's placement.

"over: L1 228 locs 152 floor tiles" counts what the repo's maps (osrs-content/maps) hold
on the source levels Jagex did NOT copy, inside the zones it did. That is the floor, roof
and furniture a whole-square copy (`~map_instance_from_square`) would put in the scene and
Jagex's does not; the client draws it, because a scripted camera more than 800 above the
ground draws all four levels (deob Statics.method7854). Black Knights' Fortress's cabbage
scene showed the fortress's roof that way until 2026-12-01 (index 4368 [723]: nine zones,
level 0 only).
"""
import argparse
import collections
import functools
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
MAPS = os.path.join(REPO, "OSRS-Content", "osrs-content", "maps")
TICK = re.compile(r"^\[(\d+)\]")
ZONE = re.compile(r"- source=\((\d+), (\d+), (\d)\), dest=\((\d+), (\d+), (\d)\), rotation=(\d)")
MAPLINE = re.compile(r"(\d) (\d+) (\d+): (.*)")


def wire_transcript(session):
    out = subprocess.run([sys.executable, os.path.join(HERE, "rsprox_index.py"), "get", str(session), "--wire"],
                         capture_output=True, text=True)
    assert out.returncode == 0, "rsprox_index.py get %s --wire failed:\n%s" % (session, out.stderr[-2000:])
    return out.stdout.strip().splitlines()[-1]


def builds(path):
    """[(tick, [(sx, sz, sl, dx, dz, dl, rot), ...])] in order, empty builds skipped"""
    tick = 0
    found = []
    current = None
    with open(path, "r", encoding="utf-8", errors="replace") as handle:
        for line in handle:
            match = TICK.match(line)
            if match:
                tick = int(match.group(1))
                current = None
                continue
            if "[rebuild_region" in line:
                current = []
                found.append((tick, current))
                continue
            if current is None:
                continue
            zone = ZONE.search(line)
            if zone:
                current.append(tuple(int(v) for v in zone.groups()))
            elif "[build_area]" not in line:
                current = None
    return [(t, zones) for t, zones in found if zones]


@functools.lru_cache(None)
def square_content(mx, mz):
    """Counter keyed (level, zone x in square, zone z in square, 'l'|'o'): locs and overlay tiles."""
    counts = collections.Counter()
    for ext in ("jm2", "jl2"):
        path = os.path.join(MAPS, "m%d_%d.%s" % (mx, mz, ext))
        if not os.path.exists(path):
            continue
        section = None
        with open(path, "r", encoding="utf-8", errors="replace") as handle:
            for line in handle:
                if line.startswith("===="):
                    section = line.strip("= \n")
                    continue
                match = MAPLINE.match(line)
                if not match:
                    continue
                level, x, z, rest = int(match.group(1)), int(match.group(2)), int(match.group(3)), match.group(4)
                if section == "MAP" and re.search(r"(^| )o", rest):
                    counts[(level, x >> 3, z >> 3, "o")] += 1
                elif section == "LOC":
                    counts[(level, x >> 3, z >> 3, "l")] += 1
    return counts


def over(zones):
    """What the source holds on levels the build left out, inside its footprint."""
    copied = {z[2] for z in zones}
    footprint = {(z[0] >> 3, z[1] >> 3) for z in zones}
    extra = collections.Counter()
    for zx, zz in footprint:
        content = square_content(zx >> 3, zz >> 3)
        for level in range(4):
            if level not in copied:
                for kind in "lo":
                    extra[(level, kind)] += content.get((level, zx & 7, zz & 7, kind), 0)
    parts = []
    for level in range(4):
        locs, floor = extra[(level, "l")], extra[(level, "o")]
        if locs or floor:
            parts.append("L%d %d locs %d floor tiles" % (level, locs, floor))
    return ", ".join(parts) or "nothing"


def groups(zones):
    """(src level, dest level, rotation) -> zones; and whether each forms a full rectangle"""
    by = collections.OrderedDict()
    for zone in zones:
        by.setdefault((zone[2], zone[5], zone[6]), []).append(zone)
    for key, members in by.items():
        sxs = sorted({m[0] >> 3 for m in members})
        szs = sorted({m[1] >> 3 for m in members})
        full = len(members) == len(sxs) * len(szs) and sxs == list(range(sxs[0], sxs[-1] + 1)) \
            and szs == list(range(szs[0], szs[-1] + 1))
        yield key, members, full


def describe(tick, zones):
    base_x = min(z[3] for z in zones) >> 6 << 6  # the copy's own square, south-west tile
    base_z = min(z[4] for z in zones) >> 6 << 6
    squares = sorted({(z[0] >> 6, z[1] >> 6) for z in zones})
    print("[%d] %d zones from %s; levels over the copy: %s" % (
        tick, len(zones), " ".join("%d_%d" % s for s in squares), over(zones)))
    one_square = len(squares) == 1
    if one_square:
        print("  (one square: the lines below keep every zone at its place in the square, so tiles"
              " stay offsets from %d_%d's south-west corner)" % squares[0])
    for (sl, dl, rot), members, full in groups(zones):
        sx0 = min(m[0] for m in members); sz0 = min(m[1] for m in members)
        sx1 = max(m[0] for m in members) + 7; sz1 = max(m[1] for m in members) + 7
        dzx0 = (min(m[3] for m in members) - base_x) >> 3; dzz0 = (min(m[4] for m in members) - base_z) >> 3
        w = (sx1 + 1 - sx0) >> 3; h = (sz1 + 1 - sz0) >> 3
        mx, mz = sx0 >> 6, sz0 >> 6
        row = "  L%d -> L%d rot %d: %2d zones  source %d..%d x %d..%d (square %d_%d +%d,+%d)  copy zones %d..%d x %d..%d" % (
            sl, dl, rot, len(members), sx0, sx1, sz0, sz1, mx, mz, sx0 - (mx << 6), sz0 - (mz << 6),
            dzx0, dzx0 + w - 1, dzz0, dzz0 + h - 1)
        print(row)
        if full and rot == 0 and sl == dl:
            at_x, at_z = ((sx0 - (mx << 6)) >> 3, (sz0 - (mz << 6)) >> 3) if one_square else (dzx0, dzz0)
            print("      ~map_instance_copy_area($handle, %d, %d, %d, %d, %d, %d_%d_%d_%d_%d);" % (
                dl, at_x, at_z, w, h, sl, mx, mz, sx0 - (mx << 6), sz0 - (mz << 6)))
        elif not full:
            print("      not a rectangle: map_instance_setchunk per zone (%s)" % " ".join(
                "%d,%d" % (m[0], m[1]) for m in members))
        else:
            print("      level %d -> %d%s: map_instance_setchunk per zone" % (
                sl, dl, ", turned" if rot else ""))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("sessions", nargs="+", help="index ids")
    parser.add_argument("--from", dest="start", type=int, default=0)
    parser.add_argument("--to", dest="end", type=int, default=1 << 30)
    parser.add_argument("--square", help="only builds copying from this map square, e.g. 47_54")
    args = parser.parse_args()
    for session in args.sessions:
        path = wire_transcript(session)
        print("== index %s  (%s)" % (session, path))
        last = None
        for tick, zones in builds(path):
            if not args.start <= tick <= args.end:
                continue
            if args.square and args.square not in {"%d_%d" % (z[0] >> 6, z[1] >> 6) for z in zones}:
                continue
            key = tuple(sorted(zones))
            if key == last:
                print("[%d] the same build again" % tick)
                continue
            last = key
            describe(tick, zones)


if __name__ == "__main__":
    main()
