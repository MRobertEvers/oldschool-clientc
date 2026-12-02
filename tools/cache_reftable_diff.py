#!/usr/bin/env python3
"""Two dat2 caches' reference tables, archive by archive: groups added, removed
and changed (CRC), without unpacking anything.

    python3 tools/cache_reftable_diff.py cache.osrs242 cache.osrs243
    python3 tools/cache_reftable_diff.py cache.osrs242 cache.osrs243 --ids 12   # changed script ids

The first look at a new cache (OSRS-Content/docs/CACHE_UPGRADE.md §0, §4, §13):
every archive present, group counts near last week's, and which client scripts
(archive 12) to round-trip. Reads only the sectors of idx255 it needs.
"""
from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "OSRS-Content" / "tools"))
from upgrade_check_scripts import container, raw  # noqa: E402

ARCHIVE_NAMES = {
    0: "anims", 1: "bases", 2: "configs", 3: "interfaces", 4: "sounds", 5: "maps", 6: "music",
    7: "models", 8: "sprites", 9: "textures", 10: "binary", 11: "jingles", 12: "clientscripts",
    13: "fonts", 14: "vorbis", 15: "instruments", 16: "worldmapdata", 17: "dbtableindex",
    18: "worldmapgeography", 19: "worldmap", 20: "worldmapground", 21: "dbtable",
    22: "gameval", 23: "mapgfx", 24: "?",
}


def reftable(cache: str, archive: int) -> dict[int, tuple[int, int]] | None:
    """group id -> (crc, version), or None when the archive has no table."""
    try:
        data = container(raw(cache, 255, archive))
    except (OSError, ValueError, AssertionError, struct.error, IndexError):
        return None
    pos = 0

    def u8() -> int:
        nonlocal pos
        pos += 1
        return data[pos - 1]

    def u16() -> int:
        nonlocal pos
        pos += 2
        return struct.unpack_from(">H", data, pos - 2)[0]

    def u32() -> int:
        nonlocal pos
        pos += 4
        return struct.unpack_from(">I", data, pos - 4)[0]

    def smart() -> int:
        return u32() & 0x7FFFFFFF if data[pos] & 0x80 else u16()

    protocol = u8()
    if protocol >= 6:
        u32()
    flags = u8()
    count = smart() if protocol >= 7 else u16()
    ids, last = [], 0
    for _ in range(count):
        last += smart() if protocol >= 7 else u16()
        ids.append(last)
    if flags & 1:
        pos += 4 * count            # name hashes
    crcs = [u32() for _ in range(count)]
    if flags & 4:
        pos += 4 * count            # uncompressed crcs
    if flags & 2:
        pos += 64 * count           # whirlpool
    if flags & 8:
        pos += 8 * count            # sizes
    versions = [u32() for _ in range(count)]
    return dict(zip(ids, zip(crcs, versions)))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("old")
    ap.add_argument("new")
    ap.add_argument("--ids", type=int, action="append", default=[],
                    help="also list the changed and added group ids of this archive")
    args = ap.parse_args()
    print(f"{'archive':<22} {'old':>7} {'new':>7} {'added':>6} {'removed':>7} {'changed':>7}")
    for a in range(25):
        o, n = reftable(args.old, a), reftable(args.new, a)
        if o is None and n is None:
            continue
        o, n = o or {}, n or {}
        added = sorted(set(n) - set(o))
        removed = sorted(set(o) - set(n))
        changed = sorted(g for g in set(o) & set(n) if o[g][0] != n[g][0])
        print(f"{a:>2} {ARCHIVE_NAMES.get(a, '?'):<19} {len(o):>7} {len(n):>7} {len(added):>6} "
              f"{len(removed):>7} {len(changed):>7}")
        if a in args.ids:
            print(f"   added:   {' '.join(map(str, added))}")
            print(f"   removed: {' '.join(map(str, removed))}")
            print(f"   changed: {' '.join(map(str, changed))}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
