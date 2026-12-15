#!/usr/bin/env python3
"""tools/organize_folders.py on a small tree written here: an old-spelling
folder is planned into its canonical one (records files moved or merged, a
script of the same name renamed for the folder it came from, every list line
rewritten, a mention elsewhere reported), the plan touches nothing, the apply
leaves the old folder gone and the lists sorted.

    python3 tools/test_organize_folders.py
"""

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FAILS = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


def write(root, rel, text):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def read(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8") as f:
        return f.read()


def tool(*args):
    p = subprocess.run([sys.executable, os.path.join(HERE, "organize_folders.py")] + list(args),
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode()


def snapshot(root):
    out = {}
    for dp, dn, fn in os.walk(root):
        for f in fn:
            p = os.path.join(dp, f)
            out[os.path.relpath(p, root)] = open(p, "rb").read()
    return out


def main():
    work = tempfile.mkdtemp(prefix="organize_folders_")
    try:
        c = os.path.join(work, "content")
        s = "server/scripts/rv/"
        write(c, s + "areas/town/configs/town.loc", "// town locs\n\n[a_loc]\nwidth=1\n")
        write(c, s + "areas/town/configs/shared.npc", "// npcs\n\n[a_npc]\nsize=1\n")
        write(c, s + "areas/town/scripts/town.rs2", "[opnpc1,a_npc]\n")
        write(c, s + "areas/area_town/configs/shared.npc", "// npcs\n\n[b_npc]\nsize=2\n")
        write(c, s + "areas/area_town/scripts/town.rs2", "[opnpc1,b_npc]\n")
        write(c, "pack/rv/loc.packsources", "// locs\n%sareas/town/configs/town.loc\n%sz/configs/z.loc\n" % (s, s))
        write(c, "pack/rv/npc.packsources", "// npcs\n%sareas/area_town/configs/shared.npc\n"
                                            "%sareas/town/configs/shared.npc\n" % (s, s))
        write(c, "pack/rv/script.packsources", "// scripts\n%sareas/area_town/scripts/town.rs2\n"
                                               "%sareas/town/scripts/town.rs2\n" % (s, s))
        # world w's copy of the official town.rs2, with Make copy's note above its line
        write(c, "server/scripts/w/replaces/areas/town/scripts/town.rs2", "[opnpc1,a_npc]\n// w's\n")
        write(c, "pack/w/script.packsources", "// w's scripts\nserver/scripts/w/replaces/areas/b/scripts/b.rs2\n"
                                             "// official-hash 0123456789abcdef\n"
                                             "server/scripts/w/replaces/areas/town/scripts/town.rs2\n")
        write(c, s + "quests/q/scripts/notes.rs2", "// see areas/town/scripts/town.rs2\n")
        write(c, s + "quests/q/scripts/staged.rs2", "// /tmp/w/scripts/areas/town/scripts/town.rs2\n")
        write(c, s + "quests/q/scripts/quoted.rs2", "// copy_tree(\"server/scripts/rv/areas/town\")\n")
        write(c, "tests/edit.sh", "edit \"rs2:$rev/areas/town/scripts/town.rs2\"\n")
        write(c, s + "areas/town/configs/town.spawn", "==== NPC ====\n")
        write(c, s + "z/configs/z.spawn", "==== NPC ====\n")
        write(c, s + "a/configs/a.spawn", "==== NPC ====\n")
        write(c, "pack/rv/spawn.packsources", "// spawns, in load order\n%sz/configs/z.spawn\n"
                                              "%sareas/town/configs/town.spawn\n%sa/configs/a.spawn\n" % (s, s, s))
        # the organizer's own form (a block, then a blank line), as the unpack writes it
        write(c, s + "areas/town/configs/shared.obj", "[a_obj]\nweight=1\n\n")
        write(c, s + "areas/area_town/configs/shared.obj", "[b_obj]\nweight=2\n\n")
        write(c, s + "areas/town/configs/town.constant", "// the town's\n^town_a = 1\n")
        write(c, s + "areas/area_town/configs/town.constant", "// the area's\n^town_b = 2\n")
        sp = os.path.join(work, "spellings.tsv")
        write(work, "spellings.tsv", "spelling_used\tcanonical_folder\tn\tnote\nareas/town\tareas/area_town\t0\t\n"
                                     "trail\tminigames/game_trail\t0\t\n")
        before = snapshot(c)
        plan = os.path.join(work, "plan")
        rc, out = tool("plan", "--content", c, "--rev", "rv", "--spellings", sp, "--spelling-only", "--out", plan)
        print(out)
        check(rc == 0 and snapshot(c) == before, "plan: no problem, and it touches nothing")
        moves = read(plan, "moves.tsv")
        check("%sareas/town/configs/shared.npc\t%sareas/area_town/configs/shared.npc\trecords\tmerge" % (s, s)
              in moves, "a records file the new folder has too is merged")
        check("%sareas/town/scripts/town.rs2\t%sareas/area_town/scripts/town_town.rs2\tscript\tmove" % (s, s)
              in moves, "a script of the same name is renamed for the folder it came from")
        check(read(plan, "lists.tsv").count("\n") == 6, "five list lines are rewritten")
        check("server/scripts/w/replaces/areas/town/scripts/town.rs2\t"
              "server/scripts/w/replaces/areas/area_town/scripts/town_town.rs2\tscript\tmove" in moves,
              "a world's copy goes where its official file goes, renamed with it")
        check("quests/q/scripts/notes.rs2" in read(plan, "refs.tsv"), "another mention is reported")
        check("quests/q/scripts/staged.rs2" in read(plan, "refs.tsv"), "a staged path's mention is reported")
        check("quests/q/scripts/quoted.rs2" in read(plan, "refs.tsv"), "a path that stops at the folder is reported")
        check("tests/edit.sh" in read(plan, "refs.tsv"), "a path after a shell's $rev/ is reported")
        check("trail" not in moves, "--spelling-only leaves a folder merge out")
        check("town.constant\tconstants\tmerge" in moves, "two constants files with no clash are merged")
        rc, out = tool("apply", "--content", c, "--plan", plan)
        print(out)
        check(rc == 0 and not os.path.exists(os.path.join(c, s, "areas/town")), "apply: the old folder is gone")
        check(read(c, s + "areas/area_town/configs/shared.npc") == "// npcs\n\n[b_npc]\nsize=2\n\n[a_npc]\nsize=1\n",
              "the merged file holds both blocks, once")
        check(read(c, s + "areas/area_town/configs/shared.obj") == "[b_obj]\nweight=2\n\n[a_obj]\nweight=1\n\n",
              "a merged file in the organizer's form stays in it (one blank line between, one at the end)")
        check(read(c, s + "areas/area_town/configs/town.constant") ==
              "// the area's\n^town_b = 2\n\n// the town's\n^town_a = 1\n", "the merged constants keep both")
        clash = os.path.join(work, "clash")
        write(clash, s + "a/configs/k.constant", "^k = 1\n")
        write(clash, s + "b/configs/k.constant", "^k = 2\n")
        write(clash, "pack/rv/script.packsources", "%sa/configs/k.constant\n%sb/configs/k.constant\n" % (s, s))
        rc, out = tool("plan", "--content", clash, "--rev", "rv", "--from", "a", "--to", "b", "--out",
                       os.path.join(work, "plan2"))
        check(rc == 1 and "both define k differently" in out, "a constant both files define differently: refused")
        check(read(c, "pack/rv/loc.packsources") == "// locs\n%sareas/area_town/configs/town.loc\n%sz/configs/z.loc\n"
              % (s, s), "a list line is rewritten and the list stays sorted")
        check(read(c, "pack/rv/spawn.packsources") == "// spawns, in load order\n%sz/configs/z.spawn\n"
              "%sareas/area_town/configs/town.spawn\n%sa/configs/a.spawn\n" % (s, s, s),
              "the spawn list keeps its load order: the renamed file in its line's place")
        check(read(c, "pack/w/script.packsources") == "// w's scripts\n// official-hash 0123456789abcdef\n"
              "server/scripts/w/replaces/areas/area_town/scripts/town_town.rs2\n"
              "server/scripts/w/replaces/areas/b/scripts/b.rs2\n",
              "a list re-sorted: the note above a path stays above it")
        check(os.path.isdir(os.path.join(c, "server/scripts/w/replaces"))
              and not os.path.exists(os.path.join(c, "server/scripts/w/replaces/areas/town")),
              "the copy's old folder goes, the world's replaces/ stays")
        check(read(c, "pack/rv/npc.packsources") == "// npcs\n%sareas/area_town/configs/shared.npc\n" % s,
              "a merged file's line goes, its target's stays")
        check(read(c, "pack/rv/script.packsources") == "// scripts\n%sareas/area_town/scripts/town.rs2\n"
              "%sareas/area_town/scripts/town_town.rs2\n" % (s, s), "the renamed script's line")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("%d check(s) failed" % len(FAILS) if FAILS else "all checks passed")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
