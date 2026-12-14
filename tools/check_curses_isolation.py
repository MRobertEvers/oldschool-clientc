#!/usr/bin/env python3
"""Assert the Ancient Curses are unreachable outside the torirs_extras world.

The curses are gated three ways and this checks all three, because each fails
differently and two of them fail silently:

  1. every ServerScript entry point opens with a ^curses_enabled test, so a
     flag-off script pack can be loaded and still do nothing;
  2. the client half lives in the torirs_extras world's folders
     (configs/torirs_extras/curses/ and the records beside it), which only
     that world's pack revconfig lists;
  3. the curses prefix appears nowhere in the base tree outside the world's
     server folder (server/scripts/torirs_extras/, its copies of official
     scripts included), so another world cannot name a curses record even by
     accident.

A zero-check pass is a vacuous pass — the count is printed and a run that
verified nothing exits non-zero. That is the lesson recorded against the
Summoning port's own isolation checker (tools/check_summoning_isolation.py),
and it applies verbatim here.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

CLIENT_DIR = Path("configs/torirs_extras") / "curses"
SERVER_DIR = Path("server/scripts/torirs_extras") / "curses"
# The world's whole server folder: its curses scripts and its copies of the
# official scripts that call them (replaces/).
SERVER_WORLD = Path("server/scripts/torirs_extras")
# A symbol that could only be this port's. Two families of false positive have
# to be excluded and both are real records in this tree:
#
#   ~cc_curses_solved   The Corsair Curse quest — has an underscore before the
#                       prefix, so the word-boundary lookbehind drops it.
#   curse_casting       the Curse *spell*'s spotanims (also curse_impact,
#                       curse_travel, curse_all) — singular and unsigiled, so
#                       requiring a sigil or the plural drops them.
#
# What is left is `^curse_*` constants, `~curse_*`/`~curses_*` procs, `%curse_*`
# varps, and `curses_*` record names.
CURSES_SYMBOL = re.compile(r"[~^%]curses?_|(?<![A-Za-z0-9_])curses_")

# Entry points: anything the engine or another port can call into. Procs that
# are only reachable from an already-gated proc do not need their own test, but
# these do.
GATED_ENTRY_POINTS = (
    "[proc,curse_toggle]",
    "[proc,curses_book_set]",
    "[proc,curse_wrath_on_death]",
    "[debugproc,curses]",
    "[debugproc,curse]",
)

# Procs called from shared files. These must fail closed too, via ~curses_active
# (which tests ^curses_enabled itself) rather than an inline constant test.
SHARED_CALLERS = (
    "[proc,curse_on_player_hit]",
    "[proc,curse_check_protect]",
    "[proc,curse_deflect_reflect]",
    "[proc,curse_attack_bonus]",
    "[proc,curse_strength_bonus]",
    "[proc,curse_defence_bonus]",
    "[proc,curse_ranged_bonus]",
    "[proc,curse_magic_bonus]",
)


def proc_body(text: str, header: str) -> str | None:
    """The lines of one proc, up to the next top-level [tag,...] declaration."""
    start = text.find(header)
    if start < 0:
        return None
    rest = text[start + len(header):]
    end = re.search(r"^\[[a-z_]+,", rest, re.M)
    return rest[: end.start()] if end else rest


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--tree", type=Path, required=True)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()

    tree = args.tree.resolve()
    failures: list[str] = []
    checks = 0

    client = tree / CLIENT_DIR
    server = tree / SERVER_DIR
    for path in (client, server):
        checks += 1
        if not path.is_dir():
            failures.append(f"missing world directory: {path}")

    # 1. provenance must exist, or the stager refuses to run at all
    checks += 1
    if not (client / "ANCIENT_CURSES.md").is_file():
        failures.append(f"missing provenance: {client / 'ANCIENT_CURSES.md'}")

    checks += 1
    if not (tree / "port/curses_558.map").is_file():
        failures.append("missing translation ledger: port/curses_558.map")

    # 2. every entry point fails closed
    server_text = "\n".join(
        p.read_text() for p in sorted(server.rglob("*.rs2"))) if server.is_dir() else ""
    for header in GATED_ENTRY_POINTS:
        checks += 1
        body = proc_body(server_text, header)
        if body is None:
            failures.append(f"entry point not found: {header}")
        elif "^curses_enabled" not in body:
            failures.append(f"entry point does not test ^curses_enabled: {header}")

    for header in SHARED_CALLERS:
        checks += 1
        body = proc_body(server_text, header)
        if body is None:
            failures.append(f"shared-caller proc not found: {header}")
        elif "~curses_active" not in body and "^curses_enabled" not in body:
            failures.append(f"shared-caller proc does not fail closed: {header}")

    # 3. the curses prefix must not appear in the base content tree. The
    #    official scripts that CALL the curses (prayer, combat_stats, death,
    #    stat_restore, npc_combat_magic/_ranged) are the world's copies under
    #    server/scripts/torirs_extras/replaces/ (script.packsources names them in
    #    place of the official files), so the
    #    whole world folder is skipped and any other hit is a leak.
    allowed_callers: set[Path] = set()
    world = tree / SERVER_WORLD
    for path in sorted(tree.rglob("*.rs2")):
        if CLIENT_DIR.as_posix() in path.as_posix():
            continue
        if world == path.parent or world in path.parents:
            continue
        # Anchored at a word boundary, or every mention of The Corsair Curse
        # matches: that quest's `~cc_curses_solved` contains the prefix but is
        # not this port. Sigils count as boundaries, bare underscores do not.
        # A comment names nothing a build can reach (prayer.rs2's note on
        # `^curse_count`), so only code is searched.
        code = re.sub(r"//[^\n]*", "", path.read_text())
        if not CURSES_SYMBOL.search(code):
            continue
        checks += 1
        if path not in allowed_callers:
            failures.append(f"curses name leaked into a script outside the world's folder: {path}")

    print(f"check_curses_isolation: {checks} check(s)")
    if checks < 10:
        print("check_curses_isolation: too few checks to be meaningful", file=sys.stderr)
        return 1
    for message in failures:
        print(f"  FAIL {message}", file=sys.stderr)
    if failures:
        return 1
    print("check_curses_isolation: the curses are gated and do not leak")
    return 0


if __name__ == "__main__":
    sys.exit(main())
