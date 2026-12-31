#!/usr/bin/env python3
"""Is a world's compiled server script pack still current against its sources?

`torirsserver-scripts`/`torirsserver-scripts-<world>` have no output file matching
their own target name, so `make` reruns their recipe -- a ~15k-script
sscompile pass -- on every single launch, `.PHONY` or not. That is safe but
slow, so the launchers ask this predicate first and skip the make invocation
when nothing that feeds sscompile has changed since script.dat/script.idx
were last written.

    exit 0   bake  -- missing/incomplete output, or an input is newer than it
    exit 1   skip  -- every input is older than the output
    exit 2   error -- usage, or a world with no pack revconfig / no script list

Callers must treat anything that is not exactly 1 as "bake": an error must
never be read as "current".

The inputs are what the world's lists name (pack/<world>/script.packsources and
the dbtable, varp and varbit lists beside it: exactly what `sscompile --sources`
reads), the lists themselves and the world's own id tables. Nothing is walked:
a file no list names is not an input, wherever it is.

Where the pack is (`--out`, when not given): the world's pack revconfig,
pack/<world>/pack_revconfig_<world>.ini, `[sources] scripts` (relative to that
file's folder). `--print-out` prints that folder and exits 0 (2 when the world
names none): the makefile and the launchers ask here rather than spell a place,
and a `set -e` caller's `out=$(... --print-out)` must not stop on it.

The stamp is the OLDEST mtime of script.dat/script.idx, not the newest: a
compile that died between the two leaves one current and one stale, and the
pair must be read as a matched set or not at all.
"""

from __future__ import annotations

import argparse
import configparser
import os
import sys
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TREE = REPO_ROOT / "OSRS-Content" / "osrs-content"

# The lists `sscompile --sources pack/<world>/script.packsources` reads
# (src/serverscript/ssc_service.c, SSC_BuildConfigParse).
LISTS = ("script.packsources", "dbtable.packsources", "varp.packsources", "varbit.packsources")

# sscompile reads only the world folder's own tables, by name (`<type>.pack`,
# the id tables, and the index packs; SSC_SymbolsLoadPackDir in
# src/serverscript/ssc_symbols.c): not its subfolders, not the pack
# revconfig and server revconfig inis beside them (hand-kept; written once by
# tools/pack_revconfig_init.py when the world was made), nor the layout's own
# packs there (`2_configs.client.pack`,
# `*.server.pack`: two dots; `24_gamevals`, `32_server`, `34_mapspawns`: an
# index past the cache's content indexes, 0..22), and not another world's
# folder. So a revconfig edited after a compile leaves the pack current.
LAST_CONTENT_INDEX = 22

STALE, FRESH, ERROR = 0, 1, 2


def _ini(path: Path) -> configparser.ConfigParser:
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False, interpolation=None)
    ini.optionxform = str
    ini.read(path, encoding="utf-8")
    return ini


def tree_world(tree: Path) -> str:
    """The tree's own world: meta.ini's `[cache] rev_name` (osrs243)."""
    rev = _ini(Path(tree) / "meta.ini").get("cache", "rev_name", fallback="").strip()
    if not rev:
        raise ValueError(f"{Path(tree) / 'meta.ini'}: no [cache] rev_name, so the tree's world is not known")
    return rev


def world_scripts_dir(tree: Path, world: str) -> Path:
    """Where a world's script pack is: its pack revconfig's `[sources] scripts`,
    relative to the revconfig's folder (pack/<world>/). ValueError when the
    world has no pack revconfig or it names no place."""
    ini_path = Path(tree) / "pack" / world / f"pack_revconfig_{world}.ini"
    if not ini_path.is_file():
        raise ValueError(f"{ini_path}: missing, so the {world} script pack's place is not known")
    scripts = _ini(ini_path).get("sources", "scripts", fallback="").strip()
    if not scripts:
        raise ValueError(f"{ini_path}: no [sources] scripts, so the {world} script pack's place is not known")
    return Path(os.path.normpath(os.path.abspath(ini_path.parent / scripts)))


def is_pack_source(name: str) -> bool:
    if not name.endswith(".pack"):
        return False
    if name.index(".") != len(name) - len(".pack"):
        return False
    head = name.split("_", 1)[0]
    return not head.isdigit() or int(head) <= LAST_CONTENT_INDEX


def world_tables(tree: Path, world: str) -> list[Path]:
    """The tables sscompile reads from the world's pack/<world>/ folder."""
    pack = Path(tree) / "pack" / world
    try:
        names = sorted(os.listdir(pack))
    except OSError:
        return []
    return [pack / n for n in names if is_pack_source(n)]


def listed_files(tree: Path, world: str) -> list[Path]:
    """The world's lists and every file they name (one path from the content
    root per line; `//`, `;` and `#` lines are comments). ValueError when the
    world has no script list."""
    pack = Path(tree) / "pack" / world
    if not (pack / LISTS[0]).is_file():
        raise ValueError(f"{pack / LISTS[0]}: missing, so the {world} world compiles no script")
    out: list[Path] = []
    for name in LISTS:
        path = pack / name
        if not path.is_file():
            continue
        out.append(path)
        with open(path, encoding="utf-8") as fh:
            for raw in fh:
                line = raw.strip()
                if not line or line.startswith(("//", ";", "#")):
                    continue
                out.append(Path(tree) / line)
    return out


def oldest_output_mtime(out_dir: Path) -> float | None:
    """The mtime of script.dat/script.idx's older half, or None if either is missing."""

    dat = out_dir / "script.dat"
    idx = out_dir / "script.idx"
    if not dat.is_file() or not idx.is_file():
        return None
    return min(dat.stat().st_mtime, idx.stat().st_mtime)


def newest_under(path: Path) -> tuple[float, Path] | None:
    """The newest (mtime, file) at or below `path` (an --input may be a
    folder: the compiler's sources), or None if it has no files."""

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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", type=Path, default=DEFAULT_TREE)
    parser.add_argument("--world", help="the world (default: the tree's own, meta.ini rev_name)")
    parser.add_argument("--out", type=Path,
                        help="the script pack (default: the world's pack revconfig `[sources] scripts`)")
    parser.add_argument("--print-out", action="store_true",
                        help="print the world's script pack folder and exit")
    parser.add_argument("--input", type=Path, action="append", default=[],
                        dest="extra",
                        help="additional input (sscompile source, Makefile, "
                             "staging tool); repeatable, missing paths are "
                             "skipped")
    parser.add_argument("--force", action="store_true",
                        help="report stale without looking (also "
                             "TORIRS_FORCE_SCRIPT_BUILD=1)")
    args = parser.parse_args()

    try:
        world = args.world or tree_world(args.tree)
        out = args.out if args.out is not None else world_scripts_dir(args.tree, world)
    except ValueError as err:
        print(f"server_scripts_stale: {err}", file=sys.stderr)
        return ERROR
    if args.print_out:
        print(out)
        return 0

    if args.force or os.environ.get("TORIRS_FORCE_SCRIPT_BUILD") == "1":
        print("server_scripts_stale: forced")
        return STALE

    try:
        inputs = listed_files(args.tree, world)
    except ValueError as err:
        # Not exit 1 (an uncaught exception's code), which means "skip".
        print(f"server_scripts_stale: {err}", file=sys.stderr)
        return ERROR

    stamp = oldest_output_mtime(out)
    if stamp is None:
        print(f"server_scripts_stale: no script pack at {out}")
        return STALE

    for path in inputs:
        if not path.is_file():
            # A list naming a file that is not there: the compile says so.
            print(f"server_scripts_stale: {path} is named by the {world} lists and missing")
            return STALE
    for path in inputs + world_tables(args.tree, world) + args.extra:
        newest = newest_under(path)
        if newest is None:
            continue
        when, member = newest
        if when > stamp:
            print(f"server_scripts_stale: {member} is newer than {out}")
            return STALE

    print(f"server_scripts_stale: {out} is up to date")
    return FRESH


if __name__ == "__main__":
    raise SystemExit(main())
