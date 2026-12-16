#!/usr/bin/env python3
"""Does the content bake still match the content tree it was baked from?

The ordinary content bake -- `torirsserver-cache`, the target that walks the
tree proper and writes `cache.<rev>.baked` -- is `.PHONY`: asking for it always
spends a full copy of a ~440 MB base cache plus a repack and a verify, which is
far too much to pay on every launch, and not asking at all lets a launcher
answer "up to date" for a cache whose records, interfaces, CS2 and sprites
are months behind the tree.

So answer the question `make` would answer for itself if the target were a real
file, and let the launchers act on it:

    exit 0   bake -- the cache is missing, incomplete, or something it reads is
             newer than the cache itself
    exit 1   skip -- every input is older than the cache
    exit 2   error -- usage, or an input that should exist does not

Callers must treat anything that is not exactly 1 as "bake".  A predicate that
cannot answer must not be read as "up to date": the failure mode of a needless
bake is two minutes, and the failure mode of a skipped one is a session spent
debugging content that was never in the cache.

The stamp is the OLDEST mtime among the cache's own files, not the newest. A
bake that died between `main_file_cache.dat2` and its idx tables leaves a cache
whose newest file is current and whose contents are a lie.
"""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TREE = REPO_ROOT / "OSRS-Content" / "osrs-content"

# What `cachepack pack --src` reads when `torirsserver-cache` packs the tree's
# world, named from cachepack itself rather than guessed: `pack/` holds the
# world's lists, its name and id packs (cp_names.c), `fields/<type>.ini` is the
# field register (cp_fields.c), and the rest is one entry per asset kind in
# cp_assets.c's `g_assets` (the clientscript kind's folder is the layout's,
# tools/content_layout.py CLIENTSCRIPTS, as cp_assets.c spells it). The
# records are not here: they are what the world's lists name
# (listed_records, below), wherever the files are.
#
# Over-watching costs a needless bake and under-watching costs a session, so a
# root whose relevance is arguable belongs in this list. What is deliberately
# NOT here is the derivation corpus — `wiki/`, `npc_stats/`, `npc_combat/`,
# `port/`. Those feed the generators that write the records, and the records
# are watched: a corpus edit that has not been regenerated has not changed what
# a bake would produce, and treating it as if it had would rebake 440 MB for a
# file cachepack never opens.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402  (tools/content_layout.py)
import server_scripts_stale  # noqa: E402  (the tree's world: meta.ini rev_name)

CONTENT_ROOTS = (
    "pack",
    "fields",
    "animsets",
    "framemaps",
    "interfaces",
    "synth",
    "maps",
    "songs",
    "models",
    "sprites",
    "textures",
    "binary",
    "jingles",
    content_layout.CLIENTSCRIPTS,
    "fonts",
    "samples",
    "patches",
    "worldmap",
    "dbindex",
    "animayas",
)

# Only a config record is a cache input: `cp_walk_find` asks for files whose
# extension names a config type, and a `.rs2` is not one of them. The world's
# script list names `.rs2` files beside the `.constant` files the records read,
# so the same filter keeps the script half out.
#
# The distinction is the whole reason the script list can be read at all. Pure
# server work needs no bake (src/makefile, `torirsserver-cache`: "Pure server work —
# scripts, db tables, params, varps, npc/loc server fields — travels by
# torirsserver-scripts + torirsserver-servpack alone"), and a predicate that did
# not filter would call the client cache stale on every `.rs2` keystroke and
# spend two minutes rebaking bytes that cannot have moved.
#
# One name per row of cp_types.c's register, plus `constant` (cp_common.c reads
# it to resolve `^names` inside the configs above).
CONFIG_EXTS = frozenset((
    "underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param",
    "seq", "spotanim", "varbit", "varp", "varc", "hitsplat", "healthbar",
    "struct", "mapelement", "dbrow", "dbtable", "constant",
))


STALE, FRESH, ERROR = 0, 1, 2


def oldest_cache_mtime(cache: Path) -> float | None:
    """The mtime of the cache's least recently written file, or None if absent."""

    if not (cache / "main_file_cache.dat2").is_file():
        return None
    stamps = [
        member.stat().st_mtime
        for member in cache.glob("main_file_cache.*")
        if member.is_file()
    ]
    return min(stamps) if stamps else None


# Last-dot equality, the rule cp_walk.h states rather than a suffix test:
# `all.npc` is a `.npc` file, `all.npc.compack` is a `.compack` one, and a name
# with no dot at all has no extension (`npc` is not a `.npc` file).
def extension_of(name: str) -> str:
    _, sep, ext = name.rpartition(".")
    return ext if sep else ""


def newest_under(path: Path) -> tuple[float, Path] | None:
    """The newest (mtime, file) at or below `path` (an asset kind's folder, or
    one file), or None if it has no files."""

    if path.is_file():
        return (path.stat().st_mtime, path)
    if not path.is_dir():
        return None
    newest: tuple[float, Path] | None = None
    for parent, _dirs, files in os.walk(path):
        for name in files:
            member = Path(parent) / name
            try:
                stamp = member.stat().st_mtime
            except OSError:
                # A file that vanished mid-walk is a tree being written right
                # now, which is the definition of stale.
                return (float("inf"), member)
            if newest is None or stamp > newest[0]:
                newest = (stamp, member)
    return newest


def listed_records(tree: Path, world: str) -> list[Path]:
    """Every config record file and constant file the world's lists name
    (pack/<world>/*.packsources: one path from the content root per line),
    each once. The lists are the only way a record file is found: nothing is
    walked, so a file no list names is not an input wherever it is."""

    pack = tree / "pack" / world
    seen: dict[Path, None] = {}
    for name in sorted(os.listdir(pack)):
        if not name.endswith(".packsources"):
            continue
        with open(pack / name, encoding="utf-8") as fh:
            for raw in fh:
                line = raw.strip()
                if not line or line.startswith(("//", ";", "#")):
                    continue
                if extension_of(line) in CONFIG_EXTS:
                    seen[tree / line] = None
    return list(seen)


def content_inputs_for(tree: Path, world: str, base: Path | None,
                       extra: list[Path]) -> list[Path]:
    """The ordinary bake's inputs: the asset kinds, the world's tables and
    lists, and the records its lists name."""

    paths = [tree / root for root in CONTENT_ROOTS]
    paths += listed_records(tree, world)
    if base is not None:
        paths.append(base)
    paths += extra
    return paths


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache", type=Path, required=True,
                        help="the cache the bake writes")
    parser.add_argument("--tree", type=Path, default=DEFAULT_TREE)
    parser.add_argument("--base", type=Path, default=None,
                        help="pristine cache the bake copies first")
    parser.add_argument("--input", type=Path, action="append", default=[],
                        dest="extra",
                        help="additional input (Makefile, packer); "
                             "repeatable, missing paths are skipped")
    parser.add_argument("--force", action="store_true",
                        help="report stale without looking (also "
                             "TORIRS_FORCE_CACHE_BAKE=1)")
    args = parser.parse_args()

    if args.force or os.environ.get("TORIRS_FORCE_CACHE_BAKE") == "1":
        print("content_cache_stale: forced")
        return STALE

    # A --tree that is not a content tree (no meta.ini naming its world, or
    # no lists for it) is a caller that cannot be answered, and "nothing has
    # changed" is the one answer that must never be invented.
    try:
        world = server_scripts_stale.tree_world(args.tree)
    except ValueError as err:
        print(f"content_cache_stale: no content tree at {args.tree}: {err}",
              file=sys.stderr)
        return ERROR
    if not (args.tree / "pack" / world).is_dir():
        print(f"content_cache_stale: no content tree at {args.tree}: no pack/{world}/",
              file=sys.stderr)
        return ERROR

    stamp = oldest_cache_mtime(args.cache)
    if stamp is None:
        print(f"content_cache_stale: no cache at {args.cache}")
        return STALE

    for path in listed_records(args.tree, world):
        if not path.is_file():
            # A list naming a file that is not there: the bake says so.
            print(f"content_cache_stale: {path} is named by the {world} lists and missing")
            return STALE

    inputs = content_inputs_for(args.tree, world, args.base, args.extra)

    for path in inputs:
        newest = newest_under(path)
        if newest is None:
            continue
        when, member = newest
        if when > stamp:
            print(f"content_cache_stale: {member} is newer than {args.cache}")
            return STALE

    print(f"content_cache_stale: {args.cache} is up to date")
    return FRESH


if __name__ == "__main__":
    raise SystemExit(main())
