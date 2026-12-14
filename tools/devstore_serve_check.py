#!/usr/bin/env python3
"""devstore_serve_check.py -- the build service (`torirspack serve`) kept resident.

    devstore_serve_check.py --torirspack EXE --sscompile EXE --repo DIR --tree DIR
                            --cache-base DIR --world W --scratch DIR [--python EXE]

<tree> is a COPY of the content tree: the check edits it. In one session folder
under <scratch>, through the service's own stdin/stdout (src/devstore/devstore.h):

  1. a first build from the base, then the editor's everyday edits one request
     each (a script body, a record field, a spawn row, a map square), and the
     same list again (no change);
  2. a crash: the service is killed (SIGKILL) between two snapshots, so what
     it built since the last one is only in its journal; an edit is made (and
     one made and undone) while no service runs, and a new service is asked
     for the one file: it cannot follow the older state, so its first build
     reads everything, and the generation is still right (step 4);
     a service closed normally writes its state and the next one follows it;
  3. the inheritance the service relies on: generations after the first hold
     only what moved (the delta's groups are the edit's, a few);
  4. the verifier: the last generation against a build from nothing must be
     byte for byte the same (`torirspack verify`, ok), and a file edited and
     NOT listed must be caught (mismatch).

Exit 0 when every check passes. Prints `CHECK ok|FAIL <what>` lines and a
summary line `devstore-serve: N checks, F failed`.
"""
import argparse
import os
import re
import shutil
import signal
import subprocess
import sys
import time

checks = 0
failed = 0


def check(ok, what):
    global checks, failed
    checks += 1
    if not ok:
        failed += 1
    print("CHECK %s %s" % ("ok" if ok else "FAIL", what), flush=True)
    return ok


class Service:
    def __init__(self, a, session, log):
        args = [a.torirspack, "serve", "--repo", a.repo, "--content", a.tree, "--world", a.world,
                "--session", session, "--cache-base", a.cache_base, "--sscompile", a.sscompile,
                "--python", a.python]
        self.log = open(log, "ab")
        self.session = session
        self.p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, bufsize=0)
        self.rid = 0

    def current(self):
        try:
            return int(open(os.path.join(self.session, "devstore", "current")).read())
        except OSError:
            return 0

    def ask(self, changed, flags=0):
        self.rid += 1
        block = "devstore-request 1\nid %d\nscope everything\nflags %d\nsince %d\n" % (self.rid, flags, self.current())
        block += "".join("changed %s\n" % c for c in changed) + "end\n"
        started = time.time()
        self.p.stdin.write(block.encode())
        self.p.stdin.flush()
        answer = {}
        while True:
            line = self.p.stdout.readline().decode("utf-8", "replace")
            if not line:
                break
            line = line.rstrip("\r\n")
            key, _, rest = line.partition(" ")
            if key in ("outcome", "generation", "parent", "message"):
                answer[key] = rest
            if line == "end":
                break
        answer["ms"] = (time.time() - started) * 1000
        print("  request %d %s: %s in %.0f ms (%s)" % (self.rid, " ".join(changed) or "(none)",
              answer.get("outcome"), answer["ms"], answer.get("message", "")), flush=True)
        return answer

    def close(self):
        self.p.stdin.close()
        self.p.wait()
        self.log.close()

    def kill(self):
        if os.name == "nt":
            self.p.kill()
        else:
            os.kill(self.p.pid, signal.SIGKILL)
        self.p.wait()
        self.log.close()


def read(path):
    with open(path, encoding="utf-8", newline="") as f:
        return f.read()


def write(path, text):
    # Replace the file (never write into one a snapshot links), as the editor saves.
    fresh = path + ".new"
    with open(fresh, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    os.replace(fresh, path)


def edit(tree, rel, pattern, replace):
    path = os.path.join(tree, rel)
    text = read(path)
    new, n = re.subn(pattern, replace, text, count=1)
    if n != 1:
        raise SystemExit("devstore_serve_check: %s: the edit's pattern %r is not there" % (rel, pattern))
    write(path, new)
    # The racy rule: an edit within 2 s of a build is hashed, not trusted by
    # its size and mtime; wait it out so the check is of the service, not of
    # that rule.
    time.sleep(2.1)
    return rel


SCRIPT = "server/scripts/torirs/thistle/thistle_den/scripts/thistle_den.rs2"
NPC = "configs/torirs/thistle.npc"
SPAWN = "server/scripts/torirs/thistle/thistle.spawn"
SQUARE = "maps/torirs/m72_57.jm2"


def edit_kind(tree, kind, n):
    if kind == "script":
        return edit(tree, SCRIPT, r'There is no room for another instance just now[^"]*"',
                    'There is no room for another instance just now (%d)."' % n)
    if kind == "npc":
        v = "25" if "\nrecol1d=24\n" in read(os.path.join(tree, NPC)) else "24"
        return edit(tree, NPC, r"\nrecol1d=\d+\n", "\nrecol1d=%s\n" % v)
    if kind == "spawn":
        return edit(tree, SPAWN, r"(thistle_elder +)468(6|7)",
                    lambda m: m.group(1) + ("4687" if m.group(2) == "6" else "4686"))
    if kind == "square":
        return edit(tree, SQUARE, r"(?m)^0 0 0: h4(1|2) u48$",
                    lambda m: "0 0 0: h4%s u48" % ("2" if m.group(1) == "1" else "1"))
    raise SystemExit("unknown edit " + kind)


def delta_groups(session, generation):
    path = os.path.join(session, "devstore", "gen", str(generation), "delta")
    try:
        text = read(path)
    except OSError:
        return -1
    groups = [line.rsplit(" ", 1)[0] for line in text.splitlines()
              if line.startswith("client-group ") or line.startswith("server-group ")]
    # A delta names each group once.
    return len(groups) if len(groups) == len(set(groups)) else -2


def verify(a, session, log):
    args = [a.torirspack, "verify", "--repo", a.repo, "--content", a.tree, "--world", a.world,
            "--session", session, "--cache-base", a.cache_base, "--sscompile", a.sscompile, "--python", a.python]
    with open(log, "ab") as out:
        rc = subprocess.call(args, stdout=out, stderr=out)
    generation = Service.current(type("S", (), {"session": session})())
    try:
        verdict = read(os.path.join(session, "devstore", "gen", str(generation), "verify"))
    except OSError:
        verdict = ""
    m = re.search(r"^verdict (\w+)$", verdict, re.M)
    return rc, (m.group(1) if m else "none")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--torirspack", required=True)
    ap.add_argument("--sscompile", required=True)
    ap.add_argument("--repo", required=True)
    ap.add_argument("--tree", required=True)
    ap.add_argument("--cache-base", required=True)
    ap.add_argument("--world", default="torirs")
    ap.add_argument("--scratch", required=True)
    ap.add_argument("--python", default="python3")
    a = ap.parse_args()
    a.tree = os.path.abspath(a.tree)
    session = os.path.join(os.path.abspath(a.scratch), "session")
    log = os.path.join(os.path.abspath(a.scratch), "serve.log")
    shutil.rmtree(session, ignore_errors=True)
    os.makedirs(a.scratch, exist_ok=True)
    if os.path.exists(log):
        os.remove(log)
    started = time.time()

    # The service refuses tools older than a source (`tools stale`); a
    # checkout just before this run leaves sources inside the stamp's racy
    # window: past it, stamped again (what `make maped-world-tools` does).
    here = os.path.dirname(os.path.abspath(a.torirspack))
    stamp = os.path.join(here, "torirspack.tools.stamp")
    listing = os.path.join(here, "torirspack.tools.list")
    for _ in range(3):
        if subprocess.call([a.torirspack, "tools-check", stamp], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL) == 0:
            break
        time.sleep(2.1)
        subprocess.call([a.torirspack, "tools-stamp", stamp, listing], stdout=subprocess.DEVNULL)

    # 1. A first build, then one request per everyday edit.
    s = Service(a, session, log)
    first = s.ask([])
    check(first.get("outcome") == "built" and s.current() == 1, "the first build from the base is generation 1")
    n = 0
    for kind in ("script", "npc", "spawn", "square"):
        n += 1
        rel = edit_kind(a.tree, kind, n)
        before = s.current()
        answer = s.ask([rel])
        check(answer.get("outcome") == "built" and s.current() == before + 1, "a %s edit builds a generation" % kind)
        groups = delta_groups(session, s.current())
        # 3. what moved, not the world (the first index-35 publish aside).
        check(0 < groups <= (4000 if kind == "script" else 16),
              "the %s edit's generation lists %d group(s): what moved" % (kind, groups))
    again = s.ask([SQUARE])
    check(again.get("outcome") == "no-change", "the same list again changes nothing")

    # 2. The crash: killed between snapshots; an edit while nothing runs.
    built_before_kill = s.current()
    s.kill()
    journal = os.path.join(session, "devstore", "state", "journal")
    check(os.path.exists(journal), "the journal holds what the snapshot does not")
    n += 1
    edit_kind(a.tree, "npc", n)                 # listed below
    n += 1
    edit_kind(a.tree, "spawn", n)               # NOT listed: the journal does not know it either
    edit_kind(a.tree, "spawn", n + 1)           # put back as it was before this step
    s = Service(a, session, log)
    answer = s.ask([NPC])
    check(answer.get("outcome") == "built" and s.current() == built_before_kill + 1,
          "a service started after a kill builds on the generation the killed one published")
    groups = delta_groups(session, s.current())
    check(0 < groups <= 16, "its generation lists %d group(s): the edit's, though it read everything" % groups)
    text = read(log)
    check("the first build reads everything" in text,
          "the new service did not follow the older state: it read everything")
    n += 1
    rel = edit_kind(a.tree, "script", n)
    answer = s.ask([rel])
    check(answer.get("outcome") == "built", "and builds the next edit as before")
    s.close()

    # 4. The verifier: the generation is a build from nothing ...
    rc, verdict = verify(a, session, log)
    check(rc == 0 and verdict == "ok", "the last generation is byte for byte a build from nothing (%s)" % verdict)
    # ... and an edit no list names is caught.
    s = Service(a, session, log)
    n += 1
    edit_kind(a.tree, "npc", n)                 # not listed
    n += 1
    rel = edit_kind(a.tree, "square", n)
    answer = s.ask([rel])
    s.close()
    check(answer.get("outcome") == "built", "a build with an edit left off its list")
    text = read(log)
    check("the state written at generation" in text and text.count("the first build reads everything") == 1,
          "a service closed normally wrote its state, and the next one followed it")
    rc, verdict = verify(a, session, log)
    check(verdict == "mismatch", "the verifier catches the edit the list left out (%s)" % verdict)

    print("devstore-serve: %d checks, %d failed (%.0f s)" % (checks, failed, time.time() - started), flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
