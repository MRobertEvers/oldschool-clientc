#!/usr/bin/env python3
"""Assert that Summoning lives only in the torirs_extras world.

What isolates Summoning is which world's lists name it, not a flag and not a
folder (docs/PACK_REVCONFIG.md, "The extras world: torirs_extras"): its
records, scripts and assets are files only that world's pack revconfig and
lists (pack/torirs_extras/*.packsources, its index packs) name. So a leak is a
name, and this checks the four places one would show:

  1. the world's lists name its Summoning modules (the `summoning_*.rs2` files
     of its script.packsources) and records, and its translation ledger exists;
  2. no other world's pack folder (pack/<world>/, its lists and generated
     tables included) names a `summoning_` record or a torirs_extras path;
  3. every `summoning_*` file the torirs_extras world's lists name is named by
     no other world's list;
  4. no script another world compiles (its script.packsources) names a
     Summoning symbol (comments aside), and the bare name `summoning` binds
     exactly one record: stat 24 in the world's own stat.pack.

A zero-check pass is a vacuous pass: the count is printed and a run that
verified nothing exits non-zero (as tools/check_curses_isolation.py does).
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import world_lists  # noqa: E402


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TREE = REPO_ROOT / "OSRS-Content" / "osrs-content"
WORLD = "torirs_extras"
# The Summoning modules: 17 lane modules and 78 familiar modules.
MODULES = 95
# A Summoning record or symbol: the prefix at a word boundary (sigils count as
# one). The base cache's own POH/quest records that merely contain the word
# ("..._summoning_...") are not matched: the prefix must start the name.
SYMBOL = re.compile(r"(?<![A-Za-z0-9_])summoning_")


def code_of(text: str) -> str:
    """`text` with // comments removed: a comment names nothing a build reads."""
    return re.sub(r"//[^\n]*", "", text)


def check(tree: Path) -> int:
    tree = tree.resolve()
    failures: list[str] = []
    checks = 0

    # 1. The world's lists name its Summoning modules and records; its ledger.
    content = str(tree)
    own = [p for p in world_lists.files(content, WORLD) if p.rsplit("/", 1)[-1].startswith("summoning_")]
    scripts = set(world_lists.listed(content, WORLD, "script"))
    modules = [p for p in own if p.endswith(".rs2") and p in scripts]
    checks += 1
    if len(modules) != MODULES:
        failures.append(f"pack/{WORLD}/script.packsources names {len(modules)} Summoning modules "
                        f"(summoning_*.rs2), not {MODULES}")
    checks += 1
    if not any(p.endswith(".obj") for p in own) or not any(p.endswith(".npc") for p in own):
        failures.append(f"pack/{WORLD}'s obj and npc lists name no summoning_* record file")
    checks += 1
    if not (tree / "port" / "summoning_530.map").is_file():
        failures.append(f"missing translation ledger: {tree / 'port' / 'summoning_530.map'}")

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

    # 3. Every summoning_* file the world's lists name is that world's alone.
    others = {w.name: set(world_lists.files(content, w.name)) for w in worlds if w.name != WORLD}
    for rel in own:
        checks += 1
        for other, named in others.items():
            if rel in named:
                failures.append(f"{rel}: a Summoning file the {other} world's lists name too")

    # 4. No script another world compiles names a Summoning symbol.
    other_scripts = sorted({p for w in others for p in world_lists.listed(content, w, "script")
                            if p.endswith(".rs2")})
    for rel in other_scripts:
        checks += 1
        if SYMBOL.search(code_of((tree / rel).read_text(encoding="utf-8", errors="replace"))):
            failures.append(f"Summoning name in a script another world compiles: {rel}")
    bindings: list[str] = []
    for path in sorted(set(list((tree / "configs" / WORLD).glob("*.pack"))
                           + [p for w in worlds for p in w.glob("*.pack")])):
        for line_no, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            line = line.split("//", 1)[0].strip()
            if line.split("=", 1)[-1].split()[0:1] == ["summoning"]:
                bindings.append(f"{path.relative_to(tree)}:{line_no}: {line}")
    checks += 1
    if len(bindings) != 1 or not bindings[0].startswith(f"pack/{WORLD}/stat.pack:") \
            or not bindings[0].endswith(": 24=summoning"):
        failures.append("the bare name 'summoning' must bind only stat 24 in "
                        f"pack/{WORLD}/stat.pack; found " + (", ".join(bindings) or "none"))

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
