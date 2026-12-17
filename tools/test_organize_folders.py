#!/usr/bin/env python3
"""tools/organize_folders.py on a small tree written here: an old-spelling
feature folder of the revision is planned into its canonical one (the files the
revision's lists name: records files moved or merged, a script of the same name
renamed for the folder it came from, every list line rewritten, a mention in a
listed file or the code checkout reported; another world's own file and a file
no list names stay), the plan touches nothing, the apply leaves the lists
sorted.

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


def h(feature, name):
    """A file of the revision rv's feature (content_layout.home)."""
    return "scripts/%s/rv/%s" % (feature, name)


def main():
    work = tempfile.mkdtemp(prefix="organize_folders_")
    try:
        c = os.path.join(work, "content")
        write(c, h("areas/town", "town.loc"), "// town locs\n\n[a_loc]\nwidth=1\n")
        write(c, h("areas/town", "shared.npc"), "// npcs\n\n[a_npc]\nsize=1\n")
        write(c, h("areas/town", "town.rs2"), "[opnpc1,a_npc]\n")
        write(c, h("areas/area_town", "shared.npc"), "// npcs\n\n[b_npc]\nsize=2\n")
        write(c, h("areas/area_town", "town.rs2"), "[opnpc1,b_npc]\n")
        write(c, "pack/rv/loc.packsources", "// locs\n%s\n%s\n" % (h("areas/town", "town.loc"), h("z", "z.loc")))
        write(c, "pack/rv/npc.packsources", "// npcs\n%s\n%s\n" % (h("areas/area_town", "shared.npc"),
                                                                    h("areas/town", "shared.npc")))
        # the files that mention the old folder, and the constants, are named by the script list too
        scripts = [h("areas/area_town", "town.constant"), h("areas/area_town", "town.rs2"),
                   h("areas/town", "town.constant"), h("areas/town", "town.rs2"), h("quests/q", "notes.rs2"),
                   h("quests/q", "quoted.rs2"), h("quests/q", "staged.rs2")]
        write(c, "pack/rv/script.packsources", "// scripts\n" + "".join(x + "\n" for x in scripts))
        # world w's list: its own file of the same feature (not the revision's:
        # it stays), and the revision's town.rs2 with a note above its line
        write(c, "scripts/areas/town/w/b.rs2", "[proc,b]\n")
        write(c, "pack/w/script.packsources", "// w's scripts\nscripts/areas/town/w/b.rs2\n"
                                             "// w names the revision's file\n"
                                             "%s\n" % h("areas/town", "town.rs2"))
        # a file in the old folder no list names is not the revision's: it stays
        write(c, h("areas/town", "notes.md"), "unlisted\n")
        write(c, h("quests/q", "notes.rs2"), "// see scripts/areas/town/rv/town.rs2\n")
        write(c, h("quests/q", "staged.rs2"), "// /tmp/w/scripts/areas/town/rv/town.rs2\n")
        write(c, h("quests/q", "quoted.rs2"), "// copy_tree(\"scripts/areas/town\")\n")
        repo = os.path.join(work, "repo")
        write(repo, "tools/edit.sh", "edit \"rs2:scripts/areas/town/$rev/town.rs2\"\n")
        write(c, h("areas/town", "town.spawn"), "==== NPC ====\n")
        write(c, h("z", "z.spawn"), "==== NPC ====\n")
        write(c, h("a", "a.spawn"), "==== NPC ====\n")
        write(c, "pack/rv/spawn.packsources", "// spawns, in load order\n%s\n%s\n%s\n" % (
            h("z", "z.spawn"), h("areas/town", "town.spawn"), h("a", "a.spawn")))
        # the organizer's own form (a block, then a blank line), as the unpack writes it
        write(c, h("areas/town", "shared.obj"), "[a_obj]\nweight=1\n\n")
        write(c, h("areas/area_town", "shared.obj"), "[b_obj]\nweight=2\n\n")
        write(c, "pack/rv/obj.packsources", "// objs\n%s\n%s\n" % (h("areas/area_town", "shared.obj"),
                                                                    h("areas/town", "shared.obj")))
        write(c, h("areas/town", "town.constant"), "// the town's\n^town_a = 1\n")
        write(c, h("areas/area_town", "town.constant"), "// the area's\n^town_b = 2\n")
        sp = os.path.join(work, "spellings.tsv")
        write(work, "spellings.tsv", "spelling_used\tcanonical_folder\tn\tnote\nareas/town\tareas/area_town\t0\t\n"
                                     "trail\tminigames/game_trail\t0\t\n")
        before = snapshot(c)
        plan = os.path.join(work, "plan")
        rc, out = tool("plan", "--content", c, "--rev", "rv", "--spellings", sp, "--spelling-only", "--repo", repo,
                       "--out", plan)
        print(out)
        check(rc == 0 and snapshot(c) == before, "plan: no problem, and it touches nothing")
        moves = read(plan, "moves.tsv")
        check("%s\t%s\trecords\tmerge" % (h("areas/town", "shared.npc"), h("areas/area_town", "shared.npc"))
              in moves, "a records file the new folder has too is merged")
        check("%s\t%s\tscript\tmove" % (h("areas/town", "town.rs2"), h("areas/area_town", "town_town.rs2"))
              in moves, "a script of the same name is renamed for the folder it came from")
        check(read(plan, "lists.tsv").count("\n") == 8, "seven list lines are rewritten")
        check("scripts/areas/town/w/" not in moves, "a world's own file in the feature is not the revision's")
        check("notes.md" not in moves, "a file no list names is not moved")
        check("quests/q/rv/notes.rs2" in read(plan, "refs.tsv"), "another mention is reported")
        check("quests/q/rv/staged.rs2" in read(plan, "refs.tsv"), "a staged path's mention is reported")
        check("quests/q/rv/quoted.rs2" in read(plan, "refs.tsv"), "a path that stops at the folder is reported")
        check("repo:tools\tedit.sh" in read(plan, "refs.tsv"), "a mention in the code checkout is reported")
        check("trail" not in moves, "--spelling-only leaves a folder merge out")
        check("town.constant\tconstants\tmerge" in moves, "two constants files with no clash are merged")
        rc, out = tool("apply", "--content", c, "--plan", plan)
        print(out)
        check(rc == 0 and not os.path.exists(os.path.join(c, h("areas/town", "town.rs2"))) and
              os.path.exists(os.path.join(c, "scripts/areas/town/w/b.rs2")),
              "apply: the revision's files have left the old folder; the world's own stays")
        check(read(c, h("areas/area_town", "shared.npc")) == "// npcs\n\n[b_npc]\nsize=2\n\n[a_npc]\nsize=1\n",
              "the merged file holds both blocks, once")
        check(read(c, h("areas/area_town", "shared.obj")) == "[b_obj]\nweight=2\n\n[a_obj]\nweight=1\n\n",
              "a merged file in the organizer's form stays in it (one blank line between, one at the end)")
        check(read(c, h("areas/area_town", "town.constant")) ==
              "// the area's\n^town_b = 2\n\n// the town's\n^town_a = 1\n", "the merged constants keep both")
        clash = os.path.join(work, "clash")
        write(clash, h("a", "k.constant"), "^k = 1\n")
        write(clash, h("b", "k.constant"), "^k = 2\n")
        write(clash, "pack/rv/script.packsources", "%s\n%s\n" % (h("a", "k.constant"), h("b", "k.constant")))
        rc, out = tool("plan", "--content", clash, "--rev", "rv", "--from", "a", "--to", "b", "--out",
                       os.path.join(work, "plan2"))
        check(rc == 1 and "both define k differently" in out, "a constant both files define differently: refused")
        check(read(c, "pack/rv/loc.packsources") == "// locs\n%s\n%s\n" % (h("areas/area_town", "town.loc"),
                                                                          h("z", "z.loc")),
              "a list line is rewritten and the list stays sorted")
        check(read(c, "pack/rv/spawn.packsources") == "// spawns, in load order\n%s\n%s\n%s\n" % (
            h("z", "z.spawn"), h("areas/area_town", "town.spawn"), h("a", "a.spawn")),
              "the spawn list keeps its load order: the renamed file in its line's place")
        check(read(c, "pack/w/script.packsources") == "// w's scripts\n// w names the revision's file\n"
              "%s\nscripts/areas/town/w/b.rs2\n" % h("areas/area_town", "town_town.rs2"),
              "another world's line follows the file; the note above a path stays above it")
        check(read(c, "pack/rv/npc.packsources") == "// npcs\n%s\n" % h("areas/area_town", "shared.npc"),
              "a merged file's line goes, its target's stays")
        check(read(c, "pack/rv/script.packsources") == "// scripts\n" + "".join(x + "\n" for x in [
            h("areas/area_town", "town.constant"), h("areas/area_town", "town.rs2"),
            h("areas/area_town", "town_town.rs2"), h("quests/q", "notes.rs2"), h("quests/q", "quoted.rs2"),
            h("quests/q", "staged.rs2")]), "the renamed script's line; the merged constants' line goes")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("%d check(s) failed" % len(FAILS) if FAILS else "all checks passed")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
