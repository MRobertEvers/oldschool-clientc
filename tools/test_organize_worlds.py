#!/usr/bin/env python3
"""tools/organize_worlds.py on a small tree it writes: a world's two-file
record made whole in its configs/<world>/ file (comments kept, a marker never
replacing a value, the emptied server file deleted and taken out of every
list naming it, its header comment kept); a param only a server or generated
layer states written `server_param` (the client packs only what the client
block stated), one both state alike kept `param`, `param=default` kept beside
server params; a disagreement (a param with two values) stops the run with
nothing written; a second run changes nothing; --check. No cache, no content
tree."""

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


def tree(root, bull_client_param="param=stabattack,4"):
    write(root, "meta.ini", "[cache]\nrev_name = osrs243\n\n[worlds]\nlist = osrs243 w w2\n")
    # The world's id table: its params, pinned and bare (server-only).
    write(root, "pack/w/param.pack", "// ours\nhuntrange\n12=pinned_ours\n")
    write(root, "fields/npc.ini", "[npc.hitpoints]\nscope = server\n\n[npc.name]\nscope = client\nclient = native\n")
    write(root, "configs/w/.revision", "w\n")
    write(root, "configs/w/farm.npc",
          "// The farm's npcs.\n\n[cow]\nname=Cow\nparam=param_7,1\n\n[bull]\nname=Bull\n%s\n" % bull_client_param)
    write(root, "configs/w/pig.npc", "[pig]\nname=Pig\nparam=default\n")
    write(root, "configs/w/hen.npc", "[hen]\nname=Hen\n")
    write(root, "server/scripts/w/farm/configs/hen.npc", "[hen]\nhitpoints=1\nparam=attackrate,4\n")
    write(root, "server/scripts/w/farm/configs/cow.npc",
          "// RSProx 12: the cow's fields.\n\n// Its hit points.\n[cow]\nhitpoints=8\nname=default\n"
          "param=huntrange,3 // ours\nparam=param_7,1\n")
    write(root, "server/scripts/w/farm/configs/bull.npc", "[bull]\nhitpoints=20\nparam=stabattack,4\n"
          "param=attackrate,5\n")
    write(root, "server/scripts/w/farm/configs/pig.npc", "[pig]\nhitpoints=3\nparam=stabattack,1\n")
    write(root, "server/scripts/w/farm/configs/server_fields.generated.npc",
          "[bull]\nhitpoints=1\nparam=huntrange,2\n\n[cow]\nparam=huntrange,9\n")
    for t in TYPES:
        files = {"npc": ["configs/w/farm.npc", "configs/w/hen.npc", "configs/w/pig.npc",
                         "server/scripts/w/farm/configs/hen.npc", "server/scripts/w/farm/configs/bull.npc",
                         "server/scripts/w/farm/configs/cow.npc", "server/scripts/w/farm/configs/pig.npc",
                         "server/scripts/w/farm/configs/server_fields.generated.npc"]}.get(t, [])
        for world in ("w", "w2"):
            write(root, "pack/%s/%s.packsources" % (world, t), "".join(f + "\n" for f in files) or "// none\n")


def main():
    work = tempfile.mkdtemp(prefix="organize_worlds_")
    try:
        # A param the client and the server state with two values: nothing written.
        root = os.path.join(work, "disagree")
        tree(root, bull_client_param="param=stabattack,9")
        before = read(root, "configs/w/farm.npc")
        rc, out = run(root)
        check(rc == 1 and "param stabattack: the client states 9" in out, "a disagreement is listed and stops the run")
        check(read(root, "configs/w/farm.npc") == before
              and os.path.exists(os.path.join(root, "server/scripts/w/farm/configs/cow.npc")),
              "and nothing is written")

        root = os.path.join(work, "content")
        tree(root)
        rc, out = run(root, "--check")
        check(rc == 1 and "[cow] is split" in out, "--check names a split record and exits 1")
        rc, out = run(root)
        check(rc == 0, "the run succeeds")
        farm = read(root, "configs/w/farm.npc")
        cow = farm[farm.index("[cow]"):farm.index("[bull]")]
        bull = farm[farm.index("[bull]"):]
        check("hitpoints=8" in cow and "server_param=huntrange,3 // ours" in cow,
              "a param only the server states is server_param in the whole block")
        check("param=param_7,1" in cow and "server_param=param_7" not in cow,
              "a param both state alike stays param")
        check("name=Cow" in cow and "name=default" not in cow, "a marker never replaces a value")
        check("huntrange,9" not in cow, "the authored layer is over the generated one")
        check("// Its hit points." in cow and "// RSProx 12: the cow's fields." in farm,
              "the block's lead comment and the deleted file's header comment are kept")
        check("param=stabattack,4" in bull and "server_param=stabattack" not in bull
              and "server_param=attackrate,5" in bull and "server_param=huntrange,2" in bull and "hitpoints=20" in bull,
              "the bull: its client's param stays, the server's own are server_param, generated folded under")
        pig = read(root, "configs/w/pig.npc")
        check("param=default" in pig and "server_param=stabattack,1" in pig,
              "`param=default` stays beside server params (the client has none)")
        hen = read(root, "configs/w/hen.npc")
        check("param=default\nserver_param=attackrate,4" in hen,
              "a client block with no param line states `param=default` before its server params")
        check(not any(os.path.exists(os.path.join(root, "server/scripts/w/farm/configs", f))
                      for f in ("cow.npc", "bull.npc", "pig.npc", "server_fields.generated.npc")),
              "the emptied server and generated files are deleted")
        check(all("farm/configs" not in read(root, "pack/%s/npc.packsources" % x) for x in ("w", "w2")),
              "and taken out of every list naming them")
        rc, out = run(root, "--check")
        check(rc == 0, "--check: nothing split")
        before = {r: read(root, r) for r in ("configs/w/farm.npc", "configs/w/pig.npc")}
        rc, out = run(root)
        check(rc == 0 and all(read(root, r) == t for r, t in before.items()), "a second run changes nothing")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("organize_worlds tests: %s" % ("all checks passed" if not failures else "%d failed" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
