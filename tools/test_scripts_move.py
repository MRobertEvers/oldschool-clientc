#!/usr/bin/env python3
"""tools/scripts_move.py on a small tree written here: scripts and records land
together in scripts/<feature>/<world>/, the lists follow line for line (the
spawn list in its order), mentions follow, what cannot be spelled is listed, a
clash stops the plan, the plan touches nothing, and a second plan finds nothing.

    python3 tools/test_scripts_move.py
"""

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import content_layout as layout  # noqa: E402
import scripts_move  # noqa: E402

FAILS = []
COUNT = [0]
S = "server/scripts/osrs243/"
T = "server/scripts/torirs/"


def check(cond, what):
    COUNT[0] += 1
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


def write(root, rel, text):
    p = os.path.join(root, rel)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def read(root, rel):
    with open(os.path.join(root, rel), encoding="utf-8", newline="") as f:
        return f.read()


def tool(*args):
    p = subprocess.run([sys.executable, os.path.join(HERE, "scripts_move.py")] + list(args),
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return p.returncode, p.stdout.decode()


def snapshot(root):
    out = {}
    for dp, dn, fn in os.walk(root):
        for f in fn:
            p = os.path.join(dp, f)
            with open(p, "rb") as fh:
                out[os.path.relpath(p, root).replace(os.sep, "/")] = fh.read()
    return out


def blocks(text):
    """The records of a record file, each its header line to the next, without
    comment lines and trailing blank lines."""
    out, cur = [], None
    for line in text.split("\n"):
        if line.startswith("["):
            cur = [line]
            out.append(cur)
        elif cur is not None and not line.startswith("//"):
            cur.append(line)
    return {"\n".join(b).rstrip("\n") + "\n" for b in out}


def fixture(c, r):
    write(c, S + "areas/area_town/scripts/hans.rs2", "// its stages: ../configs/town.constant\n[opnpc1,hans]\n")
    write(c, S + "areas/area_town/configs/town.constant", "^a = 1\n")
    write(c, S + "areas/area_town/configs/town.npc", "[hans]\nname=Hans\n")
    write(c, S + "skill_combat/configs/bas/attack.obj", "[sword]\nname=Sword\n")
    write(c, S + "skill_cooking/configs/inv/configs/cakes/cakes.obj", "[cake]\nname=Cake\n")
    write(c, S + "player/login.rs2", "[login,_]\n")
    write(c, S + "player/configs/player.varp", "[v]\nscope=perm\n")
    write(c, S + "engine.constant", "^e = 1\n")
    write(c, S + "selftest/quests/quest_x/play/ledger.tsv", "a\n")
    write(c, S + "areas/zeb/configs/zeb.spawn", "==== NPC ====\n")
    write(c, S + "areas/amy/configs/amy.spawn", "==== NPC ====\n")
    write(c, T + ".revision", "")
    write(c, T + "replaces/areas/area_town/scripts/hans.rs2", "[opnpc1,hans]\n")
    write(c, T + "thistle/quest_thistlewick/scripts/quest.rs2", "// see scripts/<feature>/torirs\n[proc,q]\n")
    write(c, S + "gameframe/frame.rs2", "[proc,frame]\n")   # a feature folder with no scripts/ or configs/
    write(c, "configs/torirs/.revision", "")
    write(c, "configs/torirs/npc.names", "1=thistle_elder\n")
    write(c, "configs/torirs/thistle.npc", "[thistle_elder]\nname=Elder\n")
    write(c, "scripts/osrs243/gameframe.cs2", "[clientscript,x]\n")
    write(c, "pack/osrs243/script.packsources", "// sorted.\n" + "".join(sorted(
        S + x + "\n" for x in ("areas/area_town/configs/town.constant", "areas/area_town/scripts/hans.rs2",
                               "engine.constant", "player/login.rs2"))))
    # load order: zeb before amy
    write(c, "pack/osrs243/spawn.packsources", "// The .spawn files under server/scripts/osrs243/, in load order.\n" +
          S + "areas/zeb/configs/zeb.spawn\n" + S + "areas/amy/configs/amy.spawn\n")
    write(c, "pack/torirs/script.packsources", "// sorted.\n" + S + "areas/area_town/configs/town.constant\n" +
          "// official-hash 12 of " + S + "areas/area_town/scripts/hans.rs2\n" +
          T + "replaces/areas/area_town/scripts/hans.rs2\n" +
          "// version of " + S + "player/login.rs2 hash 0123456789abcdef\n" +
          T + "thistle/quest_thistlewick/scripts/quest.rs2\n")
    write(c, "pack/torirs/npc.packsources", "// sorted.\nconfigs/torirs/thistle.npc\n" +
          S + "areas/area_town/configs/town.npc\n")
    write(c, "pack/torirs/pack_revconfig_torirs.ini", "scripts = ../../server/scripts/build_torirs\n")
    write(r, "docs/a.md", "See `server/scripts/osrs243/areas/area_town/scripts/hans.rs2:3`, `areas/area_town/configs/`,\n"
          "`skill_combat/configs/bas/attack.obj`, server/scripts/<rev>/<area>/configs/<x>.npc and\n"
          "`scripts/osrs243/gameframe.cs2`. LostCity's content/scripts/areas/area_town/scripts/hans.rs2 is theirs.\n")
    # each of these is read alike by a plan of the moved tree: a second plan changes none
    write(r, "docs/b.md", "The frame: server/scripts/osrs243/gameframe.\n"
          "A feature only torirs has: server/scripts/osrs243/quests/quest_thistlewick/.\n"
          "New layout already: scripts/<feature>/osrs243, scripts/<p>/<w>, scripts/<feature>/<world>.\n"
          "Clientscripts: scripts/<rev>/x.cs2, scripts/<new rev>/, and `scripts/osrs243`.\n"
          "Another tree: (GreatOlm.java, LeftClaw.java, scripts/*)\n")
    write(r, "tools/t.py", "P = os.path.join(ROOT, \"server\", \"scripts\", \"osrs243\", \"areas\", \"area_town\",\n"
          "                 \"configs\", \"town.npc\")\nR = \"server/scripts/%s/\" % rev\n")
    write(r, "src/a.c", "/* areas/area_town/configs/town.constant */\nsnprintf(p, n, \"%s/server/scripts/%s\", d, w);\n")
    write(r, "tools/organize_data/rules.tsv", "type\tid\tname\trule\thome_folder\thome_file\n"
          "npc\t1\thans\tr\tareas/area_town\tconfigs/town.npc\n"
          "obj\t2\tcake\tr\tskill_cooking\tconfigs/inv/configs/cakes/cakes.obj\n"
          "npc\t3\tx\tr\tstay\t-\n")
    write(r, "tools/organize_data/fallback_homes.tsv", "type\tname\twhy\tfallback\thome\n"
          "npc\thans\tabsent\t3 family\tareas/area_town/configs/town.npc\n")


def main():
    work = tempfile.mkdtemp(prefix="scripts_move_")
    try:
        c, r, p = (os.path.join(work, x) for x in ("content", "repo", "plan"))
        fixture(c, r)
        before = snapshot(c), snapshot(r)
        rc, out = tool("plan", "--content", c, "--repo", r, "--out", p)
        check(rc == 0 and " 0 problem(s)" in out, "the plan has no problem:\n" + out)
        check((snapshot(c), snapshot(r)) == before, "the plan touches nothing")
        hand = read(p, "hand.tsv")
        check("src/a.c" in hand and "tools/t.py" in hand, "a path a program formats is listed for a person")
        rc, out = tool("apply", "--content", c, "--repo", r, "--plan", p)
        check(rc == 0, "apply: " + out)
        now = snapshot(c)
        for f in ("scripts/areas/area_town/osrs243/hans.rs2", "scripts/areas/area_town/osrs243/town.npc",
                  "scripts/areas/area_town/torirs/hans.rs2", "scripts/skill_combat/osrs243/bas/attack.obj",
                  "scripts/skill_cooking/osrs243/inv/cakes/cakes.obj", "scripts/player/osrs243/login.rs2",
                  "scripts/general/osrs243/engine.constant", "scripts/quests/quest_thistlewick/torirs/quest.rs2",
                  "scripts/areas/area_thistlewick/torirs/thistle.npc", "clientscripts/osrs243/gameframe.cs2",
                  "selftest/osrs243/quests/quest_x/play/ledger.tsv", "configs/torirs/npc.names"):
            check(f in now, f)
        check(not os.path.exists(os.path.join(c, "server")), "server/ is gone")
        spawn = read(c, "pack/osrs243/spawn.packsources").split("\n")
        check(spawn[1:3] == ["scripts/areas/zeb/osrs243/zeb.spawn", "scripts/areas/amy/osrs243/amy.spawn"],
              "the spawn list keeps its load order")
        lines = read(c, "pack/torirs/script.packsources").split("\n")
        at = lines.index("scripts/areas/area_town/torirs/hans.rs2")
        check(lines[at - 1] == "// official-hash 12 of scripts/areas/area_town/osrs243/hans.rs2",
              "a note above a path travels with it and names the new path")
        at = lines.index("scripts/quests/quest_thistlewick/torirs/quest.rs2")
        check(lines[at - 1] == "// version of scripts/player/osrs243/login.rs2 hash 0123456789abcdef",
              "a `version of` note names the other world's file where it moved")
        for f in sorted(now):
            if f.endswith(".packsources"):
                named = [x for x in read(c, f).split("\n") if x and not x.startswith("//")]
                check(all(os.path.isfile(os.path.join(c, x)) for x in named), f + ": every line names a file")
                check("spawn" in f or named == sorted(named), f + ": sorted")
        check(read(c, "scripts/areas/area_town/osrs243/hans.rs2").startswith("// its stages: town.constant\n"),
              "a mention beside the file")
        check("build/scripts/torirs" in read(c, "pack/torirs/pack_revconfig_torirs.ini"), "the build output's place")
        md = read(r, "docs/a.md")
        check("`scripts/areas/area_town/osrs243/hans.rs2:3`, `areas/area_town/osrs243/`" in md, "mentions in prose: " + md)
        check("scripts/<area>/<rev>/<x>.npc" in md, "a pattern of a path")
        check("`clientscripts/osrs243/gameframe.cs2`" in md, "a clientscript")
        check("content/scripts/areas/area_town/scripts/hans.rs2 is theirs" in md, "another tree's path stays")
        md = read(r, "docs/b.md")
        for want, what in (("The frame: scripts/gameframe/osrs243.\n", "a feature folder with no scripts/ or configs/"),
                           ("only torirs has: scripts/quests/quest_thistlewick/osrs243/.\n",
                            "a feature only another world has"),
                           ("already: scripts/<feature>/osrs243, scripts/<p>/<w>, scripts/<feature>/<world>.\n",
                            "a new-layout pattern stays"),
                           ("Clientscripts: clientscripts/<rev>/x.cs2, clientscripts/<new rev>/, and `clientscripts/osrs243`.\n",
                            "an old clientscript folder, by world or revision placeholder"),
                           ("LeftClaw.java, scripts/*)\n", "`scripts/*` is not a world's clientscripts")):
            check(want in md, what + ": " + md)
        check(read(c, "scripts/quests/quest_thistlewick/torirs/quest.rs2").startswith("// see scripts/<feature>/torirs\n"),
              "a feature placeholder followed by a world is not a clientscript folder")
        check("scripts/gameframe/osrs243/frame.rs2" in now, "the feature folder's file")
        py = read(r, "tools/t.py")
        check('"scripts", "areas", "area_town", "osrs243", "town.npc"' in py, "a path joined from literals: " + py)
        check('"server/scripts/%s/"' in py, "a formatted path is left for a person")
        check("area_town/osrs243/town.constant" in read(r, "src/a.c"), "a comment in a program")
        rows = read(r, "tools/organize_data/rules.tsv").split("\n")
        check(rows[1].endswith("areas/area_town\ttown.npc") and rows[2].endswith("skill_cooking\tinv/cakes/cakes.obj")
              and rows[3].endswith("stay\t-"), "the organize tables' homes")
        check(read(r, "tools/organize_data/fallback_homes.tsv").split("\n")[1].endswith(
            "\tscripts/areas/area_town/osrs243/town.npc"), "a table's home column, in full from the content root")
        rc, out = tool("plan", "--content", c, "--repo", r, "--out", p)
        check(rc == 0 and "plan: 0 file(s) move" in out and " 0 mention(s) in 0 file(s)" in out
              and " 0 organize table(s)" in out and " 0 split" in out, "a second plan finds nothing: " + out.split("\n")[0])
        check(read(p, "refs.tsv").count("\n") == 1, "a second plan rewrites no mention: " + read(p, "refs.tsv"))
        check(layout.split("scripts/areas/area_town/osrs243/bas/x.obj", ["osrs243"]) ==
              ("areas/area_town", "osrs243", "bas/x.obj"), "split undoes home")
        kept, taken = scripts_move.split_records("// the port\n[a]\nx=1\n\n// of b\n[b]\nx=2\n\n[c]\nx=3\n", r"[ab]$")
        check(kept == "// the port\n[c]\nx=3\n" and taken == "[a]\nx=1\n\n// of b\n[b]\nx=2\n",
              "a split keeps the file's header, and a record's comment with the record: %r %r" % (kept, taken))

        # records of one feature in two files of one name: one file, one list line; the same record in both: refused
        shutil.rmtree(c)
        shutil.rmtree(r)
        fixture(c, r)
        os.makedirs(os.path.join(c, "pack/torirs_extras"))
        X = "server/scripts/torirs_extras/curses/configs/curses.varp"
        write(c, X, "// server's\n[drain]\nscope=temp\n")
        write(c, "configs/torirs_extras/curses.varp", "// client's\n[mask]\nclientcode=default\n")
        write(c, "pack/torirs_extras/varp.packsources", "// sorted.\nconfigs/torirs_extras/curses.varp\n" + X + "\n")
        check(tool("plan", "--content", c, "--out", p)[0] == 0 and tool("apply", "--content", c, "--plan", p)[0] == 0,
              "two files of distinct records join")
        check(read(c, "scripts/skill_prayer/torirs_extras/curses/curses.varp") ==
              "// server's\n[drain]\nscope=temp\n\n// client's\n[mask]\nclientcode=default\n", "the joined file")
        check(read(c, "pack/torirs_extras/varp.packsources") ==
              "// sorted.\nscripts/skill_prayer/torirs_extras/curses/curses.varp\n", "its one list line")
        shutil.rmtree(c)
        fixture(c, r)
        os.makedirs(os.path.join(c, "pack/torirs_extras"))
        write(c, X, "[mask]\nscope=temp\n")
        write(c, "configs/torirs_extras/curses.varp", "[mask]\nclientcode=default\n")
        rc, out = tool("plan", "--content", c, "--out", p)
        check(rc == 1 and "both state mask" in out, "a record in both files stops the plan")

        # two files for one path, a file no list line can name, a stale plan
        shutil.rmtree(c)
        fixture(c, r)
        write(c, S + "player/scripts/login.rs2", "[login,_]\n")
        rc, out = tool("plan", "--content", c, "--out", p)
        check(rc == 1 and "2 files would take this path" in out, "two files for one path stop the plan")
        os.remove(os.path.join(c, S + "player/scripts/login.rs2"))
        os.remove(os.path.join(c, S + "engine.constant"))
        rc, out = tool("plan", "--content", c, "--out", p)
        check(rc == 1 and "engine.constant is not there" in out, "a list line naming no file stops the plan")
        write(c, S + "engine.constant", "^e = 1\n")
        check(tool("plan", "--content", c, "--out", p)[0] == 0, "the plan again")
        write(c, S + "areas/area_town/scripts/new.rs2", "[proc,n]\n")
        was = snapshot(c)
        rc, out = tool("apply", "--content", c, "--plan", p)
        check(rc != 0 and "plan again" in out, "a tree that moved on refuses the plan")
        check(snapshot(c) == was, "and is not touched")

        # the rs2012 port's records split by use: every one of the four SPLITS runs,
        # patterns ending in $ included; each record keeps its bytes; the marker stays
        shutil.rmtree(c)
        fixture(c, r)
        E = "configs/torirs_extras/rs2012."
        recs = {
            "npc": ("[rs2012_qbd]\nname=QBD\n", "[rs2012_tormented_demon_magic]\nname=TD\n",
                    "[rs2012_tormented_demon_magic_x]\nname=not TD\n"),
            "seq": ("[rs2012_seq_6600]\nframes=1\n", "[rs2012_seq_660]\nframes=2\n", "[rs2012_seq_10924]\nframes=3\n"),
            "obj": ("[rs2012_obj_1]\nname=a\n", "[rs2012_obj_6746]\nname=b\n", "[rs2012_obj_14478]\nname=c\n"),
            "spotanim": ("[rs2012_qbd_fire]\nmodel=1\n", "[rs2012_td_fire]\nmodel=2\n", "[rs2012_td_ice]\nmodel=3\n"),
        }
        tdwants = {"npc": [1], "seq": [1], "obj": [1], "spotanim": [1, 2]}
        M = scripts_move.REMAP_MARKER + "\n"
        mark = {"npc": M, "seq": "", "obj": M, "spotanim": M}    # as in the tree: the seqs have no retex rows
        for t, rs in recs.items():
            write(c, E + t, mark[t] + "\n".join(rs))
            write(c, "pack/torirs_extras/%s.packsources" % t, "// sorted.\n" + E + t + "\n")
        before_recs = {t: set(rs) for t, rs in recs.items()}
        rc, out = tool("plan", "--content", c, "--out", p)
        check(rc == 0 and " 4 split," in out, "all four splits run: " + out.split("\n")[0])
        rc, out = tool("apply", "--content", c, "--plan", p)
        check(rc == 0, "apply with the splits: " + out)
        Q = "scripts/bosses/boss_queen_black_dragon/torirs_extras/rs2012."
        for t, rs in recs.items():
            td = read(c, scripts_move.TD + t)
            qbd = read(c, Q + t)
            check(td == mark[t] + "\n".join(rs[i] for i in tdwants[t]),
                  "the Tormented Demons' %s records, under the file's bake marker if it has one: %r" % (t, td))
            check(qbd.startswith(mark[t] + rs[0]), "the marker stays in the old file: " + t)
            got = blocks(td) | blocks(qbd)
            check(len(blocks(td)) + len(blocks(qbd)) == len(got) and got == before_recs[t], "every %s record keeps its bytes: %r" % (t, sorted(got ^ before_recs[t])))
            check(read(c, "pack/torirs_extras/%s.packsources" % t) == "// sorted.\n%s\n%s\n" % tuple(
                sorted((Q + t, scripts_move.TD + t))), "the list names both files: " + t)
        rc, out = tool("plan", "--content", c, "--out", p)
        check(rc == 0 and "plan: 0 file(s) move" in out and " 0 split," in out and " 0 mention(s)" in out,
              "a second plan after the splits finds nothing: " + out.split("\n")[0])

        # a CRLF tree (a Windows checkout) is refused, not half rewritten
        shutil.rmtree(c)
        fixture(c, r)
        with open(os.path.join(c, "pack/osrs243/script.packsources"), "rb") as f:
            body = f.read()
        with open(os.path.join(c, "pack/osrs243/script.packsources"), "wb") as f:
            f.write(body.replace(b"\n", b"\r\n"))
        shutil.rmtree(p, ignore_errors=True)
        was = snapshot(c), snapshot(r)
        rc, out = tool("plan", "--content", c, "--repo", r, "--out", p)
        check(rc != 0 and "CRLF" in out, "a CRLF list stops the plan: " + out)
        check((snapshot(c), snapshot(r)) == was and not os.path.exists(p), "and nothing is written")
    finally:
        shutil.rmtree(work)
    print("test_scripts_move: %d checks, %d failed" % (COUNT[0], len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
