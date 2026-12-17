#!/usr/bin/env python3
"""Generate the quests feature's quest_progress.enum (the file the world's
enum list names).

Which var holds each quest's stage is the client's own table: clientscript
`quest_progress_get` (4024) is a switch on the quest's dbrow that returns one
varp or varbit per quest. The server needs the same fact the other way round
-- "this var is quest X's stage" -- so that a write to it can queue
`[proc,quest_progress_changed]` (the recent-quest varbits, RSProx 4680/4682).

Two enums, keyed on the var's id: `quest_progress_varp` and
`quest_progress_varbit`, each -> the quest dbrow.

And the table the client's own way round, `[proc,quest_progress](dbrow)(int)`
in the quests feature's quest_progress.rs2 (the world's script list
names it): the server asks "has this quest started"
with the client's rule (`~quest_status`, quest_journal.rs2), so the questlist's
Read journal opens the same view the client's overview chrome expects.

Regenerate both after a cache bump:

    python3 tools/quest_gate/gen_quest_progress_enum.py
"""
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
CONTENT = os.path.join(ROOT, "OSRS-Content", "osrs-content")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from var_ids import var_ids  # noqa: E402
import content_layout  # noqa: E402  (tools/content_layout.py)
import world_files  # noqa: E402  (the world's files, as its lists name them)

# A var's name carries no id; its table has it (tools/var_ids.py).
VAR_IDS = var_ids(CONTENT)
WORLD = world_files.world(CONTENT)
CS2 = os.path.join(CONTENT, content_layout.clientscript(WORLD, "quest_progress_get.cs2"))
DBROWS = os.path.join(CONTENT, "pack", "osrs243", "dbrow.pack")


def listed_file(kind, name):
    """The one file pack/<world>/<kind>.packsources names `name`: the
    generator rewrites files the world already lists, wherever they are."""
    rel = world_files.find(name, kind, CONTENT)
    if rel is None:
        sys.exit("%s: pack/%s/%s.packsources names no single %s" % (name, WORLD, kind, name))
    return os.path.join(CONTENT, rel)


def main():
    OUT = listed_file("enum", "quest_progress.enum")
    OUT_PROC = listed_file("script", "quest_progress.rs2")
    names = {}
    with open(DBROWS) as f:
        for line in f:
            m = re.match(r"^(\d+)=(\S+)$", line.strip())
            if m:
                names[int(m.group(1))] = m.group(2)

    rows = {"varp": [], "varb": []}
    # (quest name, var symbol) in the client's case order, for the proc.
    by_quest = []
    keys = None
    with open(CS2) as f:
        for line in f:
            line = line.strip()
            m = re.match(r"^case (.+) :$", line)
            if m:
                keys = [k.strip() for k in m.group(1).split(",")]
                continue
            m = re.match(r"^return\((%(varp|varbit)_\w+)\);$", line)
            if m and keys:
                for k in keys:
                    if k == "default":
                        continue
                    row = int(k)
                    if row not in names:
                        sys.exit("quest_progress_get: dbrow %d has no name in %s" % (row, DBROWS))
                    kind = "varb" if m.group(2) == "varbit" else "varp"
                    rows[kind].append((VAR_IDS[(m.group(2), m.group(1)[1:])], names[row], row))
                    by_quest.append((names[row], m.group(1)))
                keys = None

    lines = [
        "// First written by tools/quest_gate/gen_quest_progress_enum.py (2026-11-26); kept by hand.",
        "//",
        "// Each quest's stage var, keyed on the var: the client's quest_progress_get",
        "// (clientscript 4024) read the other way round. A script's write to one",
        "// of these queues [proc,quest_progress_changed] on the player's engine",
        "// queue (the quests feature's recent_quests.rs2).",
        "",
    ]
    for kind, symbol in (("varp", "quest_progress_varp"), ("varb", "quest_progress_varbit")):
        seen = {}
        lines += ["[%s]" % symbol, "inputtype=int", "outputtype=dbrow", "default=null"]
        for var, name, row in sorted(rows[kind]):
            if var in seen:
                # One var, two quests: the client reads it for both, the
                # server can name one. Keep the first and say so.
                lines.append("// %s %d is also %s's stage (dbrow %d)" % (kind, var, name, row))
                continue
            seen[var] = name
            lines.append("val=%d,%s" % (var, name))
        lines.append("")
    with open(OUT, "w") as f:
        f.write("\n".join(lines))
    print("%s: %d varps, %d varbits" % (OUT, len(rows["varp"]), len(rows["varb"])))

    proc = [
        "// First written by tools/quest_gate/gen_quest_progress_enum.py (2026-11-26); kept by hand.",
        "//",
        "// The client's quest_progress_get (clientscript 4024): a quest's stage var,",
        "// or -1 for a quest the client keeps no stage for.",
        "",
        "[proc,quest_progress](dbrow $quest)(int)",
    ]
    for name, var in by_quest:
        proc += ["if ($quest = %s) {" % name, "    return(%s);" % var, "}"]
    proc += ["return(-1);", ""]
    with open(OUT_PROC, "w") as f:
        f.write("\n".join(proc))
    print("%s: %d quests" % (OUT_PROC, len(by_quest)))


if __name__ == "__main__":
    main()
