#!/usr/bin/env python3
"""tools/organize_worlds.py on a small tree it writes: a world's two-file
record made whole in its configs/<world>/ file (comments kept, a marker never
replacing a value, the emptied server file deleted and taken out of every
list naming it, its header comment kept), a record whose server layer states
a client param its client body lacks left split with its generated layer
folded into its authored server block, a second run changing nothing, and
--check. No cache, no content tree."""

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "organize_worlds.py")
TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param", "seq", "spotanim", "varbit",
         "varp", "varc", "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable")
failures = []


def write(root, rel, text):
    path = os.path.join(root, rel)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", newline="\n") as f:
        f.write(text)


def read(root, rel):
    with open(os.path.join(root, rel)) as f:
        return f.read()


def check(ok, what):
    print("%s %s" % ("ok  " if ok else "FAIL", what))
    if not ok:
        failures.append(what)


def run(root, *extra):
    p = subprocess.run([sys.executable, TOOL, "--content", root, "--world", "w"] + list(extra),
                       capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def tree(root):
    write(root, "pack/osrs243/param.names", "// ours\nhuntrange\n12=pinned_ours\n")
    write(root, "fields/npc.ini", "[npc.hitpoints]\nscope = server\n\n[npc.name]\nscope = client\nclient = native\n")
    write(root, "configs/w/.revision", "w\n")
    write(root, "configs/w/farm.npc",
          "// The farm's npcs.\n\n[cow]\nname=Cow\nparam=param_7,1\n\n[bull]\nname=Bull\n")
    write(root, "server/scripts/w/farm/configs/cow.npc",
          "// RSProx 12: the cow's fields.\n\n// Its hit points.\n[cow]\nhitpoints=8\nname=default\n"
          "param=huntrange,3 // ours\n")
    write(root, "server/scripts/w/farm/configs/bull.npc", "[bull]\nhitpoints=20\nparam=stabattack,4\n\n"
          "[goat]\nhitpoints=5\nparam=stabattack,2\n")
    write(root, "configs/w/goat.npc", "[goat]\nname=Goat\n")
    write(root, "configs/w/pig.npc", "[pig]\nname=Pig\nparam=default\n")
    write(root, "server/scripts/w/farm/configs/pig.npc", "[pig]\nhitpoints=3\nparam=stabattack,1\n")
    write(root, "configs/osrs243/all.npc.compack", "7=goat\n")
    write(root, "server/scripts/w/farm/configs/server_fields.generated.npc",
          "[bull]\nhitpoints=1\nparam=huntrange,2\n\n[cow]\nparam=huntrange,9\n")
    for t in TYPES:
        files = {"npc": ["configs/w/farm.npc", "configs/w/goat.npc", "configs/w/pig.npc",
                         "server/scripts/w/farm/configs/bull.npc", "server/scripts/w/farm/configs/pig.npc",
                         "server/scripts/w/farm/configs/cow.npc",
                         "server/scripts/w/farm/configs/server_fields.generated.npc"]}.get(t, [])
        for world in ("w", "w2"):
            write(root, "pack/%s/%s.packsources" % (world, t), "".join(f + "\n" for f in files) or "// none\n")


def main():
    work = tempfile.mkdtemp(prefix="organize_worlds_")
    try:
        root = os.path.join(work, "content")
        tree(root)
        rc, out = run(root, "--check")
        check(rc == 1 and "[cow] is split" in out, "--check names a split record and exits 1")
        rc, out = run(root, "--same-client")
        check(rc == 0, "the run succeeds (--same-client: the apply's mode)")
        farm = read(root, "configs/w/farm.npc")
        cow = farm[farm.index("[cow]"):farm.index("[bull]")]
        check("hitpoints=8" in cow and "param=huntrange,3 // ours" in cow, "the cow's server fields are in its block")
        check("name=Cow" in cow and "name=default" not in cow, "a marker never replaces a value")
        check("param=huntrange,9" not in cow, "the authored layer is over the generated one")
        check("// Its hit points." in cow and "// RSProx 12: the cow's fields." in farm,
              "the block's lead comment and the deleted file's header comment are kept")
        check(not os.path.exists(os.path.join(root, "server/scripts/w/farm/configs/cow.npc")),
              "the emptied server file is deleted")
        check(all("cow.npc" not in read(root, "pack/%s/npc.packsources" % x) for x in ("w", "w2")),
              "and taken out of every list naming it")
        check("stays split" in out and "param=stabattack,4" in out,
              "a server layer stating a client param the client body lacks stays split, said")
        bull = read(root, "server/scripts/w/farm/configs/bull.npc")
        check("hitpoints=20" in bull and "param=huntrange,2" in bull and "hitpoints=1" not in bull,
              "its generated layer is folded under its authored block")
        check(not os.path.exists(os.path.join(root, "server/scripts/w/farm/configs/server_fields.generated.npc")),
              "and the generated file is gone")
        before = {r: read(root, r) for r in ("configs/w/farm.npc", "server/scripts/w/farm/configs/bull.npc")}
        rc, out = run(root, "--same-client")
        check(rc == 0 and all(read(root, r) == t for r, t in before.items()), "a second run changes nothing")
        # The owner's rule (the client and server never disagree): a world's
        # own record is made whole and its client gains the params; a world's
        # copy of a revision record (the revision's id table names it) stays.
        rc, out = run(root)
        farm = read(root, "configs/w/farm.npc")
        check(rc == 0 and "param=stabattack,4" in farm[farm.index("[bull]"):] and "hitpoints=20" in farm,
              "without --same-client a world's own record is whole")
        check("[bull] whole: its client gains param=stabattack,4" in out, "and what its client gains is said")
        check("[goat] stays split" in out and "copy of a revision record" in out
              and "[goat]" in read(root, "server/scripts/w/farm/configs/bull.npc"),
              "a world's copy of a revision record stays split, said")
        pig = read(root, "configs/w/pig.npc")
        check("param=stabattack,1" in pig and "param=default" not in pig,
              "a client block's `param=default` goes when a layer brings a real param")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("organize_worlds tests: %s" % ("all checks passed" if not failures else "%d failed" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
