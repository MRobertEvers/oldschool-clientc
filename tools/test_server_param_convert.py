#!/usr/bin/env python3
"""tools/server_param_convert.py on a small tree it writes: (a) a server-only
param (a bare param.names name) becomes server_param in the revision's and a
world's files; (b) a labelled revision's Jagex param its order row's 249[...]
does not list becomes server_param, one the row lists stays; a world's own
Jagex param stays; position, value and comment kept; `param=default` stated
where only server params are left; the serverfields table converted; a
record stating one name both ways and a world-only record with a Jagex param
stop the run with nothing written; --check; a second run changes nothing."""

import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "server_param_convert.py")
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
    p = subprocess.run([sys.executable, TOOL, "--content", root] + list(extra), capture_output=True, text=True)
    return p.returncode, p.stdout + p.stderr


def tree(root, extra_rev="", extra_world_server=""):
    rev = "osrs243"
    write(root, "pack/%s/pack_revconfig_%s.ini" % (rev, rev), "[sources]\nrev = %s\nconfigs = configs/%s\n" % (rev, rev))
    write(root, "pack/w/pack_revconfig_w.ini", "[sources]\nrev = %s\nconfigs = configs/%s configs/w\n" % (rev, rev))
    write(root, "pack/%s/param.names" % rev, "// ours\ndeath_drop\n3000=pinned_ours\n")
    write(root, "configs/%s/all.param.compack" % rev, "14=attackrate\n0=stabattack\n")
    write(root, "configs/%s/all.npc.compack" % rev, "1=man\n2=woman\n")
    write(root, "configs/%s/all.npc.order" % rev, "1=2 249[14]\n2=2\n")
    write(root, "pack/%s/client.crcs" % rev, "group=9 crc=0 ids=0-2\n")
    write(root, "pack/%s/npc.serverfields" % rev, "hitpoints=1\nparam=death_drop,null\n")
    home = "server/scripts/%s/areas/town/configs/town.npc" % rev
    write(root, home, "[man]\nname=Man\nparam=attackrate,4 // the cache's\nparam=stabattack,2\n"
                      "param=death_drop,bones\nhitpoints=7\n" + extra_rev + "\n[woman]\nname=Woman\nparam=death_drop,bones\n")
    write(root, "configs/w/w.npc", "[w_guard]\nname=Guard\nparam=attackrate,6\nparam=death_drop,ashes\n")
    write(root, "server/scripts/w/guard/configs/guard.npc", "[w_spy]\nhitpoints=3\n" + extra_world_server)
    for world in (rev, "w"):
        files = [home] + (["configs/w/w.npc", "server/scripts/w/guard/configs/guard.npc"] if world == "w" else [])
        write(root, "pack/%s/npc.packsources" % world, "".join(f + "\n" for f in files))


def main():
    work = tempfile.mkdtemp(prefix="server_param_convert_")
    home = "server/scripts/osrs243/areas/town/configs/town.npc"
    try:
        root = os.path.join(work, "both")
        tree(root, extra_rev="server_param=attackrate,9\n")
        before = read(root, home)
        rc, out = run(root)
        check(rc == 1 and "would be stated both as param and as server_param" in out and read(root, home) == before,
              "a name that would be stated both ways stops the run, nothing written")

        root = os.path.join(work, "spy")
        tree(root, extra_world_server="param=attackrate,5\n")
        rc, out = run(root)
        check(rc == 1 and "is it meant for a client?" in out, "a world-only record's Jagex param stops the run")

        root = os.path.join(work, "ok")
        tree(root)
        rc, out = run(root, "--check")
        check(rc == 1 and "would be made" in out, "--check: changes pending, exit 1, nothing written")
        rc, out = run(root)
        check(rc == 0, "the run succeeds")
        town = read(root, home)
        man = town[town.index("[man]"):town.index("[woman]")]
        woman = town[town.index("[woman]"):]
        check("param=attackrate,4 // the cache's" in man and "\nparam=attackrate" in man,
              "(b) a Jagex param the row lists stays param, its comment kept")
        check("server_param=stabattack,2" in man, "(b) a Jagex param the row does not list becomes server_param")
        check("server_param=death_drop,bones" in man and man.index("stabattack") < man.index("death_drop"),
              "(a) a server-only param becomes server_param, in place")
        check("param=default\nserver_param=death_drop,bones" in woman,
              "a block left with only server params states param=default before them")
        w = read(root, "configs/w/w.npc")
        check("\nparam=attackrate,6" in w and "server_param=death_drop,ashes" in w,
              "a world's own Jagex param stays param; its server-only param becomes server_param")
        check(read(root, "pack/osrs243/npc.serverfields") == "hitpoints=1\nserver_param=death_drop,null\n",
              "the serverfields table states server_param")
        rc, out = run(root, "--check")
        check(rc == 0 and "0 change(s)" in out, "a second run changes nothing")
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("server_param_convert tests: %s" % ("all checks passed" if not failures else "%d failed" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
