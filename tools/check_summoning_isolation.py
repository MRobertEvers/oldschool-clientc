#!/usr/bin/env python3
"""Assert that Summoning lives only in the torirs_extras world.

What isolates Summoning is where it is, not a flag (docs/PACK_REVCONFIG.md,
"The extras world: torirs_extras"): its client records and assets are in the
world's folders (configs/torirs_extras/, <kind>/torirs_extras/), its scripts
in server/scripts/torirs_extras/summoning/, and only that world's pack
revconfig and script.packsources list them. So a leak is a name or a path, and
this checks the four places one would show:

  1. the folders exist, with their provenance and translation ledger;
  2. no other world's pack folder (pack/<world>/, its generated tables
     included) names a `summoning_` record or a torirs_extras path, and the
     torirs_extras world's script.packsources names the world's files;
  3. no file named `summoning_*` sits outside a torirs_extras folder (the
     port/ translation ledgers aside: no pack reads them);
  4. no script another world compiles names a Summoning symbol (comments
     aside), and the bare name `summoning` binds exactly one record: stat 24
     in the world's own stat.pack.

A zero-check pass is a vacuous pass: the count is printed and a run that
verified nothing exits non-zero (as tools/check_curses_isolation.py does).
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TREE = REPO_ROOT / "OSRS-Content" / "osrs-content"
WORLD = "torirs_extras"
CLIENT_DIR = Path("configs") / WORLD / "summoning"
SERVER_DIR = Path("server/scripts") / WORLD / "summoning"
SERVER_WORLD = Path("server/scripts") / WORLD
# A Summoning record or symbol: the prefix at a word boundary (sigils count as
# one). The base cache's own POH/quest records that merely contain the word
# ("..._summoning_...") are not matched: the prefix must start the name.
SYMBOL = re.compile(r"(?<![A-Za-z0-9_])summoning_")
# Tracked script build outputs of the old lanes (server/scripts/build_*/) are
# binaries no world compiles from.
SKIP_PARTS = {".git"}


def code_of(text: str) -> str:
    """`text` with // comments removed: a comment names nothing a build reads."""
    return re.sub(r"//[^\n]*", "", text)


def in_world_folder(rel: Path) -> bool:
    return WORLD in rel.parts


def check(tree: Path) -> int:
    tree = tree.resolve()
    failures: list[str] = []
    checks = 0

    # 1. The world's Summoning folders, provenance and ledger.
    for path in (tree / CLIENT_DIR, tree / SERVER_DIR):
        checks += 1
        if not path.is_dir():
            failures.append(f"missing world directory: {path}")
    for path in (tree / CLIENT_DIR / "PROVENANCE.md", tree / SERVER_DIR / "PROVENANCE.md",
                 tree / "port" / "summoning_530.map"):
        checks += 1
        if not path.is_file():
            failures.append(f"missing provenance or ledger: {path}")

    # 2. Only the torirs_extras world lists Summoning.
    pack_root = tree / "pack"
    worlds = sorted(p for p in pack_root.iterdir() if p.is_dir()) if pack_root.is_dir() else []
    checks += 1
    if not any(w.name == WORLD for w in worlds):
        failures.append(f"no pack/{WORLD}/ world folder")
    for world in worlds:
        if world.name == WORLD:
            continue
        for path in sorted(world.rglob("*")):
            if not path.is_file() or path.suffix in {".md"}:
                continue
            checks += 1
            text = path.read_text(encoding="utf-8", errors="replace")
            for line_no, line in enumerate(text.splitlines(), start=1):
                line = line.split("//", 1)[0].split(";", 1)[0]
                if SYMBOL.search(line) or f"/{WORLD}/" in line or line.strip().endswith(f"/{WORLD}"):
                    failures.append(f"{path.relative_to(tree)}:{line_no}: world {world.name} "
                                    f"names Summoning or the {WORLD} folders: {line.strip()}")
    sources = pack_root / WORLD / "script.packsources"
    checks += 1
    if not sources.is_file() or f"server/scripts/{WORLD}/" not in sources.read_text(encoding="utf-8"):
        failures.append(f"{sources}: names no file under server/scripts/{WORLD}/")

    # 3. Every summoning_* file is in a torirs_extras folder.
    for path in tree.rglob("summoning_*"):
        rel = path.relative_to(tree)
        if SKIP_PARTS & set(rel.parts) or not path.is_file():
            continue
        if rel.parts[0] == "port":
            continue
        if rel.parts[:2] == ("server", "scripts") and rel.parts[2].startswith("build_"):
            continue
        checks += 1
        if not in_world_folder(rel):
            failures.append(f"Summoning file outside the {WORLD} folders: {rel}")

    # 4. No script another world compiles names a Summoning symbol.
    world_scripts = tree / SERVER_WORLD
    for path in sorted((tree / "server" / "scripts").rglob("*.rs2")):
        if world_scripts == path.parent or world_scripts in path.parents:
            continue
        checks += 1
        if SYMBOL.search(code_of(path.read_text(encoding="utf-8", errors="replace"))):
            failures.append(f"Summoning name in a script other worlds compile: {path.relative_to(tree)}")
    bindings: list[str] = []
    for path in sorted(list((tree / "configs" / WORLD).glob("*.names"))
                       + list((tree / "configs" / WORLD).glob("*.pack"))
                       + [p for w in worlds for p in w.glob("*.names")]
                       + [p for w in worlds for p in w.glob("*.pack")]):
        for line_no, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            line = line.split("//", 1)[0].strip()
            if line.split("=", 1)[-1].split()[0:1] == ["summoning"]:
                bindings.append(f"{path.relative_to(tree)}:{line_no}: {line}")
    checks += 1
    if len(bindings) != 1 or not bindings[0].startswith(f"configs/{WORLD}/stat.pack:") \
            or not bindings[0].endswith(": 24=summoning"):
        failures.append("the bare name 'summoning' must bind only stat 24 in "
                        f"configs/{WORLD}/stat.pack; found " + (", ".join(bindings) or "none"))

    print(f"check_summoning_isolation: {checks} check(s)")
    if checks < 10:
        print("check_summoning_isolation: too few checks to be meaningful", file=sys.stderr)
        return 1
    for message in failures:
        print(f"  FAIL {message}", file=sys.stderr)
    if failures:
        return 1
    print(f"check_summoning_isolation: Summoning lives only in the {WORLD} world")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tree", type=Path, default=DEFAULT_TREE)
    parser.add_argument("--check", action="store_true",
                        help="accepted for the makefile's call; checking is all this does")
    args = parser.parse_args()
    return check(args.tree)


if __name__ == "__main__":
    raise SystemExit(main())
