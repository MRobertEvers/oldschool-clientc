#!/usr/bin/env python3
"""No server-only id in a client cache (docs/PACK_REVCONFIG.md, "The wire").

A name of ours that no table pins is server-only: the build numbers it from
its namespace's first server-only id (tools/name_ids.py, the twin of
rscache_nameids.c), past every pinned id, and no client cache may hold a
record there. This reads a built client cache's config groups and fails on
any file id at or past that start, naming the record.

    python3 tools/check_client_ids.py --content <tree> --cache <client dat2 dir>

Exit 0: clean. Exit 1: a server-only id is in the client cache.
"""
import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import name_ids  # noqa: E402
from pack_names_migrate import cache_file_ids  # noqa: E402

# Namespace -> config group in index 2 (rscache dat2_configs.h).
CONFIG_GROUPS = {
    "underlay": 1, "idk": 3, "overlay": 4, "inv": 5, "loc": 6, "enum": 8,
    "npc": 9, "obj": 10, "param": 11, "seq": 12, "spotanim": 13,
    "varbit": 14, "varp": 16, "hitsplat": 32, "healthbar": 33, "struct": 34,
    "dbrow": 38, "dbtable": 39,
}


def leaks(content, groups):
    """[(ns, id, name)] for every client-cache file id at or past its
    namespace's first server-only id. `groups`: group -> file ids."""
    out = []
    for ns, group in sorted(CONFIG_GROUPS.items()):
        high = name_ids.high_water(content, ns)
        names = {i: n for n, i, _p, _l in name_ids.name_ids(content, ns)}
        if high < 0 and not names:
            continue  # no member index and no table: the tree says nothing here
        base = name_ids.server_only_base(high)
        for ident in groups.get(group, []):
            if ident >= base:
                out.append((ns, ident, names.get(ident, "?")))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--cache", required=True, help="a built client cache (dat2 directory)")
    args = ap.parse_args()
    found = leaks(args.content, cache_file_ids(Path(args.cache), 2))
    for ns, ident, name in found:
        print(f"check_client_ids: {args.cache}: {ns} {ident} ({name}) is server-only "
              f"and in the client cache")
    if found:
        return 1
    print(f"check_client_ids: {args.cache}: no server-only id in {len(CONFIG_GROUPS)} config groups")
    return 0


if __name__ == "__main__":
    sys.exit(main())
