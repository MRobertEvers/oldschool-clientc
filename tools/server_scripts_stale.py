#!/usr/bin/env python3
"""Is a compiled server script pack still current against its sources?

`torirsserver-scripts`/`torirsserver-scripts-<world>` have no output file matching
their own target name, so `make` reruns their recipe -- a ~15k-script
sscompile pass -- on every single launch, `.PHONY` or not. That is safe but
slow, so the launchers ask this predicate first and skip the make invocation
when nothing that feeds sscompile has changed since script.dat/script.idx
were last written.

    exit 0   bake  -- missing/incomplete output, or an input is newer than it
    exit 1   skip  -- every input is older than the output
    exit 2   error -- usage, or a --tree whose server/scripts is missing

Callers must treat anything that is not exactly 1 as "bake": an error must
never be read as "current".

The stamp is the OLDEST mtime of script.dat/script.idx, not the newest: a
compile that died between the two leaves one current and one stale, and the
pair must be read as a matched set or not at all.
"""

from __future__ import annotations

import argparse
import os
import sys
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TREE = REPO_ROOT / "OSRS-Content" / "osrs-content"

# server/scripts holds both the .rs2 sources sscompile reads (--src) and the
# build*/ directories sscompile writes into. Walking the source tree for
# freshness must prune the output dirs, or the plain build would always look
# stale right after a world's build (build_<world>) runs, and vice versa.
#
# By PREFIX, not by a list of names: a list of known names once missed two
# packs added later, and each of them made every other pack look stale forever.
# Now that a pack's output directory
# is a build parameter (TORIRSSERVER_SCRIPT_OUT) rather than one of a fixed few, a
# list of known names cannot be kept correct at all.
def is_output_dir(path) -> bool:
    name = Path(path).name
    return name == "build" or name.startswith("build_")


# The tree's own names are its revision's folder, pack/<rev>/ (meta.ini
# `[cache] rev_name`, tools/name_ids.py tree_pack); there is no pack/ root.
# sscompile reads only that folder's own tables (`<type>.pack`, the id
# tables, and the index packs; SSC_SymbolsLoadPackDir in
# src/serverscript/ssc_symbols.c): not its subfolders, not the pack
# revconfig and server revconfig inis beside them (hand-kept; written once by
# tools/pack_revconfig_init.py when the world was made), nor the layout's own
# packs there (`2_configs.client.pack`,
# `*.server.pack`: two dots; `24_gamevals`, `32_server`, `34_mapspawns`: an
# index past the cache's content indexes, 0..22), and not another world's
# folder. So a revconfig edited after a compile leaves the pack current.
LAST_CONTENT_INDEX = 22


def is_pack_source(name: str) -> bool:
    if not name.endswith(".pack"):
        return False
    if name.index(".") != len(name) - len(".pack"):
        return False
    head = name.split("_", 1)[0]
    return not head.isdigit() or int(head) <= LAST_CONTENT_INDEX


def tree_pack_sources(tree: Path) -> list[Path]:
    """The tables sscompile reads from the tree's pack/<rev>/ folder."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402  (tools/name_ids.py)
    pack = Path(name_ids.tree_pack(str(tree)))
    try:
        names = sorted(os.listdir(pack))
    except OSError:
        return []
    return [pack / n for n in names if is_pack_source(n)]

STALE, FRESH, ERROR = 0, 1, 2


def oldest_output_mtime(out_dir: Path) -> float | None:
    """The mtime of script.dat/script.idx's older half, or None if either is missing."""

    dat = out_dir / "script.dat"
    idx = out_dir / "script.idx"
    if not dat.is_file() or not idx.is_file():
        return None
    return min(dat.stat().st_mtime, idx.stat().st_mtime)


def newest_under(path: Path, prune=None) -> tuple[float, Path] | None:
    """The newest (mtime, file) at or below `path`, or None if it has no files."""

    if path.is_file():
        return (path.stat().st_mtime, path)
    if not path.is_dir():
        return None
    newest: tuple[float, Path] | None = None
    for parent, dirs, files in os.walk(path):
        if prune:
            dirs[:] = [d for d in dirs if not prune(Path(parent) / d)]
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


def inputs_for(tree: Path, extra: list[Path]) -> list[tuple[Path, object]]:
    # configs/ is walked whole (the worlds' own configs/<world>/ included):
    # sscompile reads only a subset, but a broader freshness check only ever
    # costs an unnecessary rebuild, never a missed one.
    paths = [
        (tree / "server" / "scripts", is_output_dir),
        (tree / "configs", None),
    ]
    paths += [(p, None) for p in tree_pack_sources(tree)]
    # A world's script list (`sscompile --sources pack/<world>/script.packsources`):
    # every world's, rather than the one --out was compiled for, by the same
    # rule. Not the rest of pack/<world>/: the generator rewrites it after a
    # compile.
    pack = tree / "pack"
    if pack.is_dir():
        paths += [(w / "script.packsources", None) for w in sorted(pack.iterdir())
                  if (w / "script.packsources").is_file()]
    paths += [(p, None) for p in extra]
    return paths


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True,
                        help="server/scripts/build or .../build_<world>")
    parser.add_argument("--tree", type=Path, default=DEFAULT_TREE)
    parser.add_argument("--input", type=Path, action="append", default=[],
                        dest="extra",
                        help="additional input (sscompile source, Makefile, "
                             "staging tool); repeatable, missing paths are "
                             "skipped")
    parser.add_argument("--force", action="store_true",
                        help="report stale without looking (also "
                             "TORIRS_FORCE_SCRIPT_BUILD=1)")
    args = parser.parse_args()

    if args.force or os.environ.get("TORIRS_FORCE_SCRIPT_BUILD") == "1":
        print("server_scripts_stale: forced")
        return STALE

    src_dir = args.tree / "server" / "scripts"
    if not src_dir.is_dir():
        print(f"server_scripts_stale: no sources at {src_dir}", file=sys.stderr)
        return ERROR

    stamp = oldest_output_mtime(args.out)
    if stamp is None:
        print(f"server_scripts_stale: no script pack at {args.out}")
        return STALE

    try:
        inputs = inputs_for(args.tree, args.extra)
    except ValueError as err:
        # meta.ini names no revision: the tree's pack folder is not known.
        # Not exit 1 (an uncaught exception's code), which means "skip".
        print(f"server_scripts_stale: {err}", file=sys.stderr)
        return ERROR
    for path, prune in inputs:
        newest = newest_under(path, prune)
        if newest is None:
            continue
        when, member = newest
        if when > stamp:
            print(f"server_scripts_stale: {member} is newer than {args.out}")
            return STALE

    print(f"server_scripts_stale: {args.out} is up to date")
    return FRESH


if __name__ == "__main__":
    raise SystemExit(main())
