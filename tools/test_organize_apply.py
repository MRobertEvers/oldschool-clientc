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
  - checks: a home of another extension, an undeclared folder.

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


def run(content, mapping, out):
    p = subprocess.run([sys.executable, os.path.join(HERE, "organize_apply.py"), "resolve",
                        "--content", content, "--rev", "rv", "--mapping", mapping, "--out", out],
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


def tree(root):
    c = os.path.join(root, "content")
    s = "server/scripts/rv/"
    write(os.path.join(c, "configs/rv/all.npc"), blocks(
        "ov_npc", "tree_npc", "two_npc", "ans_npc", "rule_npc", "stay_npc", "loose_npc", "fb_npc",
        "spelt_npc", "bad_npc", "kept_npc"))
    write(os.path.join(c, "configs/rv/all.npc.compack"),
          "".join("%d=%s\n" % (i, n) for i, n in enumerate(
              ["ov_npc", "tree_npc", "two_npc", "ans_npc", "rule_npc", "stay_npc", "loose_npc",
               "fb_npc", "spelt_npc", "bad_npc", "kept_npc"])))
    write(os.path.join(c, s + "areas/area_a/configs/a.npc"), blocks("tree_npc", "two_npc", "ov_npc"))
    write(os.path.join(c, s + "doors/configs/doors.npc"), blocks("two_npc"))
    write(os.path.join(c, s + "areas/oldspell/configs/old.npc"), blocks("server_only_npc"))
    write(os.path.join(c, s + "npc/configs/anims.generated.npc"), blocks("ans_npc", "gen_only_npc"))
    write(os.path.join(c, "pack/rv/npc.packsources"), "// list\n" + "".join(p + "\n" for p in [
        "configs/rv/all.npc", s + "areas/area_a/configs/a.npc", s + "areas/oldspell/configs/old.npc",
        s + "doors/configs/doors.npc", s + "npc/configs/anims.generated.npc"]))
    write(os.path.join(c, s + "areas/area_b/scripts/b.rs2"), "")
    return c


def mapping(root, overrides_round=1, bad_type=False, undeclared=False):
    m = os.path.join(root, "mapping")
    if os.path.isdir(m):
        shutil.rmtree(m)
    head = ["type", "id", "name", "home_folder", "home_file", "confidence", "reason"]
    tsv(os.path.join(m, "rules.tsv"), ["type", "id", "name", "rule", "home_folder", "home_file"], [
        ["npc", "4", "rule_npc", "follows_owner", "areas/area_b", "configs/b.npc"],
        ["npc", "3", "ans_npc", "follows_owner", "areas/area_b", "configs/ruled.npc"],
        ["npc", "9", "bad_npc", "single_script_folder", "", "configs/.npc"]])
    tsv(os.path.join(m, "answers/0000.tsv"), head, [
        ["npc", "0", "ov_npc", "areas/area_b", "configs/b.npc", "high", "r"],
        ["npc", "3", "ans_npc", "areas/area_b", "configs/b.%s" % ("loc" if bad_type else "npc"), "high", "r"],
        ["npc", "5", "stay_npc", "stay", "-", "low", "r"],
        ["npc", "7", "fb_npc", "stay", "-", "low", "r"],
        ["npc", "8", "spelt_npc", "areas/spelt" if not undeclared else "areas/nowhere", "configs/s.npc",
         "high", "r"],
        ["npc", "10", "kept_npc", "areas/area_oldspell", "configs/k.npc", "high", "r"]])
    over = [["npc", "0", "ov_npc", "areas/area_b", "areas/area_c", "configs/c.npc", "why"]]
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
        ["npc", "fb_npc", "deviates/stay", "3 family", "npc/configs/fb.npc"],
        ["npc", "tree_npc", "deviates/stay", "3 family", "npc/configs/never.npc"]])
    return m


def main():
    root = tempfile.mkdtemp(prefix="organize_apply_")
    try:
        c = tree(root)
        out = os.path.join(root, "resolved.tsv")
        s = "server/scripts/rv/"
        rc, text, t = run(c, mapping(root), out)
        print(text)
        check(rc == 0, "the mapping resolves with no problem")
        check(t[("npc", "ov_npc")][1:] == (s + "areas/area_c/configs/c.npc", "override1:0000"),
              "an override of its round moves a record, even one the tree has")
        check(t[("npc", "tree_npc")][1:] == (s + "areas/area_a/configs/a.npc", "tree"),
              "a record in one feature file keeps it (and its fallback line is not taken)")
        check(t[("npc", "two_npc")][1:] == (s + "areas/area_a/configs/a.npc", "tree:1-of-2"),
              "two feature files: the area file over the aspect file")
        check(t[("npc", "ans_npc")][1:] == (s + "areas/area_b/configs/b.npc", "answer:0000"),
              "an answer over rules.tsv, and over a generated statement")
        check(t[("npc", "rule_npc")][1:] == (s + "areas/area_b/configs/b.npc", "rule:follows_owner"),
              "rules.tsv where nothing else decides")
        check(t[("npc", "stay_npc")][1:] == ("_unpack", "stay"), "`stay` is _unpack")
        check(t[("npc", "loose_npc")][1:] == ("_unpack", "unmapped"), "an unmapped record is _unpack")
        check(t[("npc", "fb_npc")][1:] == (s + "npc/configs/fb.npc", "fallback:deviates"),
              "a fallback home for a record that would stay")
        check(t[("npc", "spelt_npc")][1:] == (s + "areas/area_spelt/configs/s.npc", "answer:0000"),
              "the mapping's folder spelled through area_spellings.tsv")
        check(t[("npc", "server_only_npc")] == ("-", s + "areas/oldspell/configs/old.npc", "tree"),
              "a server-only record (no id) keeps its tree file and its folder's spelling")
        check("tree folder areas/oldspell kept" in text, "the kept tree spelling is a note")
        check(t[("npc", "gen_only_npc")][1:] == (s + "npc/configs/anims.npc", "generated"),
              "a record only a generated file states goes beside it")
        check(t[("npc", "bad_npc")][1:] == ("_unpack", "unmapped") and
              "mapping line not applied (no folder or no file name): rule npc [bad_npc]" in text,
              "a mapping line with no folder is not applied, and said")
        check(t[("npc", "kept_npc")][1:] == (s + "areas/oldspell/configs/k.npc", "answer:0000") and
              "mapping home in areas/area_oldspell kept in the tree's areas/oldspell" in text,
              "a place the tree has under an old spelling only keeps the tree's folder (no second folder)")
        check(len(t) == 13 and t[("npc", "ov_npc")][0] == "0", "every record once, with its id")
        rc, text, t = run(c, mapping(root, overrides_round=3), out)
        check(t[("npc", "ov_npc")][1:] == (s + "areas/area_a/configs/a.npc", "tree") and
              "override3 outside its round (answered in round 1): 1" in text,
              "an override of another round is not applied, and said")
        rc, text, t = run(c, mapping(root, bad_type=True), out)
        check(rc == 1 and "home server/scripts/rv/areas/area_b/configs/b.loc is not a .npc file" in text,
              "check: a home of another type's extension")
        rc, text, t = run(c, mapping(root, undeclared=True), out)
        check(rc == 1 and "folder areas/nowhere is neither in the tree nor declared" in text,
              "check: an undeclared folder")
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print("%d check(s) failed" % len(FAILS) if FAILS else "all checks passed")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
