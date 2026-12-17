#!/usr/bin/env python3
"""tools/organize_apply.py resolve, on a small tree and mapping written here.

Each precedence rule decides one record, each check fires once:

  - an override applies to the answers of its own round only;
  - a record the tree states in one feature file keeps it; in several, the
    area file wins over an aspect file (doors, attack_anims, ...);
  - an answer, then rules.tsv; `stay` and an unmapped record go to `_unpack`;
  - a fallback home is taken only by a record that would stay in `_unpack`;
  - a record only generated files state goes beside the first one;
  - the folder of a mapping home is spelled through area_spellings.tsv; a tree
    folder keeps its spelling (a note), and a mapping home whose canonical
    folder the tree lacks while it has the same place under the old spelling
    goes to the tree's folder (never a second folder for one place);
  - a mapping line with no folder or file name is not applied (a note);
  - rules_unpack.tsv homes a record the rest leaves in `_unpack`, a `stay`
    answer included; `=<type>:<name>` follows that record's home (its file, or
    the same-named file of the follower's type beside it), and a follower of a
    record that stays in `_unpack` stays too (a note);
  - rules_lostcity_tables.tsv, then rules_unused.tsv (`=unused`: unused_home.tsv
    names the folder and file, `<type>` in it) home what rules_unpack.tsv leaves;
  - an answer of batch 0500 on (round 4) replaces an earlier `stay`, and the
    round-3 overrides do not touch it;
  - checks: a home of another extension, an undeclared folder;
  - the tree's folders are the features of the files the revision's lists
    name (a script's included): --folder-renames counts their records and
    scripts; another world's list is not read.

    python3 tools/test_organize_apply.py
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


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def tsv(path, header, rows):
    write(path, "\t".join(header) + "\n" + "".join("\t".join(r) + "\n" for r in rows))


def blocks(*names):
    return "".join("[%s]\nname=x\n\n" % n for n in names)


def run(content, mapping, out, *extra):
    p = subprocess.run([sys.executable, os.path.join(HERE, "organize_apply.py"), "resolve",
                        "--content", content, "--rev", "rv", "--mapping", mapping, "--out", out] + list(extra),
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    text = p.stdout.decode()
    table = {}
    if os.path.isfile(out):
        with open(out, encoding="utf-8") as f:
            for i, line in enumerate(f):
                r = line.rstrip("\n").split("\t")
                if i:
                    table[(r[0], r[2])] = (r[1], r[3], r[4])
    return p.returncode, text, table


def h(feature, name):
    """A file of the revision rv's feature (content_layout.home)."""
    return "scripts/%s/rv/%s" % (feature, name)


def tree(root):
    c = os.path.join(root, "content")
    write(os.path.join(c, "scripts/_unpack/rv/all.npc"), blocks(
        "ov_npc", "tree_npc", "two_npc", "ans_npc", "rule_npc", "stay_npc", "loose_npc", "fb_npc",
        "spelt_npc", "bad_npc", "kept_npc", "ru_stay_npc", "ru_loose_npc", "follow_npc", "follow_left_npc",
        "late_npc", "unused_npc", "table_npc", "empty_npc"))
    write(os.path.join(c, "pack/rv/npc.pack"),
          "".join("%d=%s\n" % (i, n) for i, n in enumerate(
              ["ov_npc", "tree_npc", "two_npc", "ans_npc", "rule_npc", "stay_npc", "loose_npc",
               "fb_npc", "spelt_npc", "bad_npc", "kept_npc", "ru_stay_npc", "ru_loose_npc", "follow_npc",
               "follow_left_npc", "late_npc", "unused_npc", "table_npc", "empty_npc"])))
    write(os.path.join(c, h("areas/area_a", "a.npc")), blocks("tree_npc", "two_npc", "ov_npc"))
    write(os.path.join(c, h("doors", "doors.npc")), blocks("two_npc"))
    write(os.path.join(c, h("areas/oldspell", "old.npc")), blocks("server_only_npc"))
    write(os.path.join(c, h("npc", "anims.generated.npc")), blocks("ans_npc", "gen_only_npc"))
    # world w's own file: no list of the revision names it, so it is not the revision's
    write(os.path.join(c, "scripts/areas/area_w/w/w.npc"), blocks("w_only_npc"))
    write(os.path.join(c, "pack/w/npc.packsources"), "scripts/areas/area_w/w/w.npc\n")
    write(os.path.join(c, "pack/rv/npc.packsources"), "// list\n" + "".join(p + "\n" for p in [
        "scripts/_unpack/rv/all.npc", h("areas/area_a", "a.npc"), h("areas/oldspell", "old.npc"),
        h("doors", "doors.npc"), h("npc", "anims.generated.npc")]))
    # area_b holds only a script: a folder of the tree because script.packsources names it
    write(os.path.join(c, h("areas/area_b", "b.rs2")), "")
    write(os.path.join(c, h("areas/oldspell", "old.rs2")), "")
    write(os.path.join(c, "pack/rv/script.packsources"), h("areas/area_b", "b.rs2") + "\n" +
          h("areas/oldspell", "old.rs2") + "\n")
    write(os.path.join(c, h("areas/area_a", "a.varp")), blocks("a_varp"))
    write(os.path.join(c, "pack/rv/varp.packsources"), h("areas/area_a", "a.varp") + "\n")
    write(os.path.join(c, "scripts/_unpack/rv/all.varbit"), blocks("a_varbit"))
    write(os.path.join(c, "pack/rv/varbit.packsources"), "scripts/_unpack/rv/all.varbit\n")
    return c


def mapping(root, overrides_round=1, bad_type=False, undeclared=False):
    m = os.path.join(root, "mapping")
    if os.path.isdir(m):
        shutil.rmtree(m)
    head = ["type", "id", "name", "home_folder", "home_file", "confidence", "reason"]
    tsv(os.path.join(m, "rules.tsv"), ["type", "id", "name", "rule", "home_folder", "home_file"], [
        ["npc", "4", "rule_npc", "follows_owner", "areas/area_b", "b.npc"],
        ["npc", "3", "ans_npc", "follows_owner", "areas/area_b", "ruled.npc"],
        ["npc", "9", "bad_npc", "single_script_folder", "", ".npc"]])
    tsv(os.path.join(m, "rules_unpack.tsv"), ["type", "id", "name", "rule", "home_folder", "home_file"], [
        ["npc", "11", "ru_stay_npc", "users_one_folder", "areas/area_b", "b.npc"],
        ["npc", "12", "ru_loose_npc", "name_prefix", "areas/area_b", "b.npc"],
        ["npc", "13", "follow_npc", "cert_of", "=npc:tree_npc", "="],
        ["npc", "14", "follow_left_npc", "cert_of", "=npc:loose_npc", "="],
        ["npc", "1", "tree_npc", "name_prefix", "areas/area_b", "b.npc"],
        ["varbit", "0", "a_varbit", "varbit_of_varp", "=varp:a_varp", "="]])
    tsv(os.path.join(m, "rules_lostcity_tables.tsv"), ["type", "id", "name", "rule", "home_folder", "home_file"], [
        ["npc", "17", "table_npc", "lostcity_idk", "areas/area_a", "kits.npc"],
        ["npc", "11", "ru_stay_npc", "lostcity_idk", "areas/area_a", "kits.npc"]])
    tsv(os.path.join(m, "rules_unused.tsv"), ["type", "id", "name", "rule", "home_folder", "home_file"], [
        ["npc", "16", "unused_npc", "unused_no_evidence", "=unused", "="],
        ["npc", "17", "table_npc", "unused_no_evidence", "=unused", "="],
        ["npc", "18", "empty_npc", "empty_no_evidence", "=unused", "="]])
    tsv(os.path.join(m, "unused_home.tsv"), ["rule", "folder", "file"], [
        ["unused_no_evidence", "areas/area_b", "unused.<type>"],
        ["empty_no_evidence", "areas/area_b", "empty.<type>"]])
    tsv(os.path.join(m, "answers/0000.tsv"), head, [
        ["npc", "0", "ov_npc", "areas/area_b", "b.npc", "high", "r"],
        ["npc", "3", "ans_npc", "areas/area_b", "b.%s" % ("loc" if bad_type else "npc"), "high", "r"],
        ["npc", "5", "stay_npc", "stay", "-", "low", "r"],
        ["npc", "7", "fb_npc", "stay", "-", "low", "r"],
        ["npc", "8", "spelt_npc", "areas/spelt" if not undeclared else "areas/nowhere", "s.npc",
         "high", "r"],
        ["npc", "10", "kept_npc", "areas/area_oldspell", "k.npc", "high", "r"],
        ["npc", "11", "ru_stay_npc", "stay", "-", "low", "r"],
        ["npc", "15", "late_npc", "stay", "-", "low", "r"]])
    tsv(os.path.join(m, "answers/0500.tsv"), head, [
        ["npc", "15", "late_npc", "areas/area_c", "c.npc", "low", "r"]])
    over = [["npc", "0", "ov_npc", "areas/area_b", "areas/area_c", "c.npc", "why"],
            ["npc", "15", "late_npc", "areas/area_b", "areas/area_b", "b.npc", "why"]]
    tsv(os.path.join(m, "reconcile/overrides.tsv" if overrides_round == 1 else "reconcile/overrides3.tsv"),
        ["type", "id", "name", "old_home_folder", "new_home_folder", "new_home_file", "why"], over)
    for f in ("overrides.tsv", "overrides2.tsv", "overrides3.tsv"):
        p = os.path.join(m, "reconcile", f)
        if not os.path.isfile(p):
            tsv(p, ["type", "id", "name", "old_home_folder", "new_home_folder", "new_home_file", "why"], [])
    tsv(os.path.join(m, "reconcile/area_spellings.tsv"), ["spelling_used", "canonical_folder", "n", "note"], [
        ["areas/spelt", "areas/area_spelt", "1", ""], ["areas/oldspell", "areas/area_oldspell", "0", ""]])
    tsv(os.path.join(m, "reconcile/folders.tsv"), ["folder", "what", "records", "merges"],
        [["areas/area_c", "c", "1", ""]])
    tsv(os.path.join(m, "answers/_folders.tsv"), ["folder", "origin", "what"], [])
    tsv(os.path.join(m, "fallback_homes.tsv"), ["type", "name", "why", "fallback", "home"], [
        ["npc", "fb_npc", "deviates/stay", "3 family", "scripts/npc/rv/fb.npc"],
        ["npc", "tree_npc", "deviates/stay", "3 family", "scripts/npc/rv/never.npc"]])
    return m


DEFAULT_NPC = ("hp 10 att 1 str 1 def 1 mag 0 rng 0 resp 25 timer 0 dd 2 wr 5 bw 1 bs 0 mr 0 nm 0 ts -1 "
               "face -1 hm 0 hr 0 mx 7 gc 1 ret 1 fm 0 hb -2 hs 1 ar 4 arng 1 dt 2 anims -1 -1 -1 drop -1 "
               "snd -1 -1 -1 sndr 0 0 hbi 0 mode 0/0 bonus 0 0 0 0 0 0 0 0 0 0 0 0 patrol 0")


def effective(root):
    """organize_apply.py effective: a checker dump and a keep run's missed list ->
    each missed field's effective value, spelled, with the engine's reason."""
    c = os.path.join(root, "eff")
    write(os.path.join(c, "pack/rv/param.packsources"), "configs/a.param\n")
    write(os.path.join(c, "configs/a.param"),
          "[damagetype]\ntype=int\ndefault=0\n\n[attack_anim]\ntype=seq\ndefault=null\n\n"
          "[combat_xp_multiplier]\ntype=int\ndefault=0\n\n[rune_type]\ntype=int\n\n")
    write(os.path.join(c, "pack/rv/npc.packsources"), "configs/a.npc\n")
    write(os.path.join(c, "configs/a.npc"), "[small_npc]\nsize=1\n\n[big_npc]\nsize=5\n\n")
    dump = os.path.join(root, "a.dump")
    write(dump, "sym 0 1 small_npc 0\nsym 0 2 big_npc 0\nsym 2 7 a_loc 0\nsym 6 3 a_varp 0\n"
                "sym 13 16777217 attack_anim 1\nsym 13 16777222 damagetype 1\n"
                "sym 13 16777321 combat_xp_multiplier 1\nsym 13 100 rune_type 0\n"
                "npcdefault -1 " + DEFAULT_NPC + "\nnpcdef 1 " + DEFAULT_NPC + "\n"
                "npcdef 2 " + DEFAULT_NPC.replace("wr 5", "wr 0") + "\n"
                "varp 3 slot 3 transmit 1 protect 0 perm 0 clientcode -1 ww 0 wr 0\n")
    missed = os.path.join(root, "missed.tsv")
    tsv(missed, ["type", "name", "home", "policy", "fields"],
        [["npc", "small_npc", "h", "keep", "facing,healthbar,defaultmode,param:attack_anim,param:damagetype,"
                                           "param:combat_xp_multiplier,attack"],
         ["npc", "big_npc", "h", "keep", "healthbar,defaultmode"],
         ["loc", "a_loc", "h", "keep", "param:rune_type"],
         ["varp", "a_varp", "h", "keep", "transmit,scope"]])
    out = os.path.join(root, "effective.tsv")
    p = subprocess.run([sys.executable, os.path.join(HERE, "organize_apply.py"), "effective", "--content", c,
                        "--rev", "rv", "--dump", dump, "--missed", missed, "--out", out],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(p.stdout.decode())
    rows = {}
    with open(out, encoding="utf-8") as f:
        for i, line in enumerate(f):
            r = line.rstrip("\n").split("\t")
            if i:
                rows[(r[1], r[2])] = (r[3], r[4])
    check(p.returncode == 0 and len(rows) == 12, "effective: every missed field gets a line")
    check(rows[("small_npc", "facing")][0] == "facing=south" and "same behaviour" in rows[("small_npc", "facing")][1],
          "effective: facing -1 is stated south (the spawn's), as the same behaviour")
    check(rows[("small_npc", "healthbar")][0] == "healthbar=healthbar_standard_30" and
          rows[("big_npc", "healthbar")][0] == "healthbar=healthbar_standard_80",
          "effective: an unset bar is the bar of the npc's size")
    check(rows[("small_npc", "defaultmode")][0] == "defaultmode=wander" and
          rows[("big_npc", "defaultmode")][0] == "defaultmode=none",
          "effective: an unstated mode is the one the radius derives")
    check(rows[("small_npc", "param:attack_anim")][0] == "server_param=attack_anim,null" and
          rows[("small_npc", "param:damagetype")][0] == "server_param=damagetype,0" and
          rows[("small_npc", "param:combat_xp_multiplier")][0] == "server_param=combat_xp_multiplier,0",
          "effective: anims -1 are null; damagetype and the xp multiplier are what npc_param answers")
    check(rows[("small_npc", "attack")] == ("attack=1", "engine field (npcdef); gains a def"),
          "effective: an engine field as the def has it, and the npc that gains a def said")
    check(rows[("a_loc", "param:rune_type")][0] == "server_param=rune_type,0", "effective: a param with no row: its default")
    check(rows[("a_varp", "transmit")][0] == "transmit=yes" and rows[("a_varp", "scope")][0] == "scope=temp",
          "effective: a varp's flags as the engine holds them")


def main():
    root = tempfile.mkdtemp(prefix="organize_apply_")
    try:
        c = tree(root)
        out = os.path.join(root, "resolved.tsv")
        renames = os.path.join(root, "renames.tsv")
        rc, text, t = run(c, mapping(root), out, "--folder-renames", renames)
        print(text)
        check(rc == 0, "the mapping resolves with no problem")
        check(t[("npc", "ov_npc")][1:] == (h("areas/area_c", "c.npc"), "override1:0000"),
              "an override of its round moves a record, even one the tree has")
        check(t[("npc", "tree_npc")][1:] == (h("areas/area_a", "a.npc"), "tree"),
              "a record in one feature file keeps it (and its fallback line is not taken)")
        check(t[("npc", "two_npc")][1:] == (h("areas/area_a", "a.npc"), "tree:1-of-2"),
              "two feature files: the area file over the aspect file")
        check(t[("npc", "ans_npc")][1:] == (h("areas/area_b", "b.npc"), "answer:0000"),
              "an answer over rules.tsv, and over a generated statement")
        check(t[("npc", "rule_npc")][1:] == (h("areas/area_b", "b.npc"), "rule:follows_owner"),
              "rules.tsv where nothing else decides")
        check(t[("npc", "stay_npc")][1:] == ("_unpack", "stay"), "`stay` is _unpack")
        check(t[("npc", "loose_npc")][1:] == ("_unpack", "unmapped"), "an unmapped record is _unpack")
        check(t[("npc", "fb_npc")][1:] == (h("npc", "fb.npc"), "fallback:deviates"),
              "a fallback home for a record that would stay")
        check(t[("npc", "spelt_npc")][1:] == (h("areas/area_spelt", "s.npc"), "answer:0000"),
              "the mapping's folder spelled through area_spellings.tsv")
        check(t[("npc", "server_only_npc")] == ("-", h("areas/oldspell", "old.npc"), "tree"),
              "a server-only record (no id) keeps its tree file and its folder's spelling")
        check("tree folder areas/oldspell kept" in text, "the kept tree spelling is a note")
        check(t[("npc", "gen_only_npc")][1:] == (h("npc", "anims.npc"), "generated"),
              "a record only a generated file states goes beside it")
        check(t[("npc", "bad_npc")][1:] == ("_unpack", "unmapped") and
              "mapping line not applied (no folder or no file name): rule npc [bad_npc]" in text,
              "a mapping line with no folder is not applied, and said")
        check(t[("npc", "kept_npc")][1:] == (h("areas/oldspell", "k.npc"), "answer:0000") and
              "mapping home in areas/area_oldspell kept in the tree's areas/oldspell" in text,
              "a place the tree has under an old spelling only keeps the tree's folder (no second folder)")
        check(t[("npc", "ru_stay_npc")][1:] == (h("areas/area_b", "b.npc"), "rule:users_one_folder"),
              "rules_unpack.tsv homes a record its answer said `stay`")
        check(t[("npc", "ru_loose_npc")][1:] == (h("areas/area_b", "b.npc"), "rule:name_prefix"),
              "rules_unpack.tsv homes an unmapped record")
        check(t[("npc", "tree_npc")][1:] == (h("areas/area_a", "a.npc"), "tree"),
              "rules_unpack.tsv never moves a record that has a home")
        check(t[("npc", "follow_npc")][1:] == (h("areas/area_a", "a.npc"), "rule:cert_of"),
              "a follow rule takes its target's home file")
        check(t[("varbit", "a_varbit")][1:] == (h("areas/area_a", "a.varbit"), "rule:varbit_of_varp"),
              "a follow rule of another type: the same-named file beside the target's")
        check(t[("npc", "follow_left_npc")][1:] == ("_unpack", "unmapped") and
              "follow rule whose target stays in _unpack" in text,
              "a follower of a record that stays in _unpack stays, and said")
        check(t[("npc", "late_npc")][1:] == (h("areas/area_c", "c.npc"), "answer:0500"),
              "an answer of round 4 replaces an earlier `stay`; round 1's override does not touch it")
        check(t[("npc", "unused_npc")][1:] == (h("areas/area_b", "unused.npc"), "rule:unused_no_evidence"),
              "rules_unused.tsv: `=unused` goes where unused_home.tsv says for its rule, the type in the file name")
        check(t[("npc", "empty_npc")][1:] == (h("areas/area_b", "empty.npc"), "rule:empty_no_evidence"),
              "an empty record: the empty rule's home")
        check(t[("npc", "table_npc")][1:] == (h("areas/area_a", "kits.npc"), "rule:lostcity_idk") and
              t[("npc", "ru_stay_npc")][1:] == (h("areas/area_b", "b.npc"), "rule:users_one_folder"),
              "rules_unpack.tsv over rules_lostcity_tables.tsv over rules_unused.tsv")
        check(len(t) == 23 and t[("npc", "ov_npc")][0] == "0", "every record once, with its id")
        with open(renames, encoding="utf-8") as f:
            ren = f.read().split("\n")[1:-1]
        check(ren == ["areas/oldspell\tareas/area_oldspell\tyes\tno\t2\t1"],
              "--folder-renames: the tree's old spelling, its records and the scripts its list names")
        rc, text, t = run(c, mapping(root, overrides_round=3), out)
        check(t[("npc", "ov_npc")][1:] == (h("areas/area_a", "a.npc"), "tree") and
              "override3 outside its round (answered in round 1): 1" in text,
              "an override of another round is not applied, and said")
        rc, text, t = run(c, mapping(root, bad_type=True), out)
        check(rc == 1 and "home scripts/areas/area_b/rv/b.loc is not a .npc file" in text,
              "check: a home of another type's extension")
        rc, text, t = run(c, mapping(root, undeclared=True), out)
        check(rc == 1 and "folder areas/nowhere is neither in the tree nor declared" in text,
              "check: an undeclared folder")
        effective(root)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print("%d check(s) failed" % len(FAILS) if FAILS else "all checks passed")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
