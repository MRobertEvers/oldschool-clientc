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
     NOT listed must be caught (mismatch);
  5. the editor's sequence, verified after every step;
  6. a catch-up after content (a maps pack list among it) was pulled while no
     editor ran is a build from nothing (pulled); files reverted outside the
     editor between sessions and written again with the bytes an older
     generation was built from are built (reverted).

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
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402  (tools/content_layout.py)
import world_lists  # noqa: E402  (tools/world_lists.py)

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
        env = dict(os.environ)
        env["TORIRSPACK_TIMES"] = "1"  # the step times in the log, for whoever reads it
        self.p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, bufsize=0,
                                  env=env)
        self.rid = 0

    def current(self):
        try:
            return int(open(os.path.join(self.session, "devstore", "current")).read())
        except OSError:
            return 0

    def ask(self, changed, flags=0, scope="everything", timeout=0):
        """timeout: seconds; past them the service is killed (a hang) and the
        answer's outcome is "timeout"."""
        self.rid += 1
        block = "devstore-request 1\nid %d\nscope %s\nflags %d\nsince %d\n" % (self.rid, scope, flags, self.current())
        block += "".join("changed %s\n" % c for c in changed) + "end\n"
        started = time.time()
        self.p.stdin.write(block.encode())
        self.p.stdin.flush()
        answer = {}
        hung = []
        watchdog = None
        if timeout:
            def stop():
                hung.append(1)
                self.p.kill()
            watchdog = threading.Timer(timeout, stop)
            watchdog.start()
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
        if watchdog:
            watchdog.cancel()
        if hung:
            answer["outcome"] = "timeout"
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


# The files the edits are made in, found by the world's lists (find_files).
SCRIPT = NPC = SPAWN = None
SQUARE = "maps/torirs/m72_57.jm2"
# torirs's own clientscript (its 12_clientscripts.pack line says file("torirs/...")).
CLIENTSCRIPT = content_layout.clientscript("torirs", "torirs_fps_cap_index.cs2")


def find_files(tree, world):
    global SCRIPT, NPC, SPAWN
    SCRIPT = world_lists.find(tree, world, "thistle_den.rs2")
    NPC = world_lists.find(tree, world, world + "/thistle.npc")
    SPAWN = world_lists.find(tree, world, world + "/thistle.spawn")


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


def copy_square(tree, rev, world, square):
    """The editor's first copy of a square: its revision files (and its
    folder's) into the world's folder, its line of the world's maps pack list
    pointed there (the editor writes it itself), then a tile line changed (a
    loc added is a .jl2 line; a floor a .jm2 one: either moves the square)."""
    made = []
    for ext in (".jm2", ".jl2", ".filepack"):
        src = os.path.join(tree, "maps", rev, square + ext)
        if os.path.exists(src):
            dst = os.path.join(tree, "maps", world, square + ext)
            shutil.copyfile(src, dst)
            made.append("maps/%s/%s%s" % (world, square, ext))
    folder = os.path.join(tree, "maps", rev, square)
    if os.path.isdir(folder):
        os.makedirs(os.path.join(tree, "maps", world, square), exist_ok=True)
        for name in sorted(os.listdir(folder)):
            shutil.copyfile(os.path.join(folder, name), os.path.join(tree, "maps", world, square, name))
            made.append("maps/%s/%s/%s" % (world, square, name))
    pack = os.path.join(tree, "pack", world, "5_maps.pack")
    text = read(pack)
    line = '= %s file("%s/%s")' % (square, rev, square)
    if line in text:
        write(pack, text.replace(line, '= %s file("%s/%s")' % (square, world, square), 1))
        made.append("pack/%s/5_maps.pack" % world)
    path = os.path.join(tree, "maps", world, square + ".jm2")
    text = read(path)
    m = re.search(r"(?m)^0 0 0: (.*)$", text)
    if not m:
        raise SystemExit("devstore_serve_check: %s has no tile 0 0 0" % path)
    write(path, text.replace(m.group(0), "0 0 0: h99 u48" if "h99" not in m.group(1) else "0 0 0: h98 u48", 1))
    time.sleep(2.1)
    return made


def put_back_square(tree, world, made):
    for rel in made:
        if rel.startswith("pack/"):
            path = os.path.join(tree, rel)
            write(path, read(path).replace('file("%s/m50_50")' % world, 'file("osrs243/m50_50")', 1))
        elif os.path.exists(os.path.join(tree, rel)):
            os.remove(os.path.join(tree, rel))
    shutil.rmtree(os.path.join(tree, "maps", world, "m50_50"), ignore_errors=True)


def pipe(a, scratch):
    """A generator under a service whose stdin is a pipe with a read pending
    (the editor server's): the child must not share that pipe. On Windows a
    child that did (python asks about its stdin at start) waited for the next
    byte the editor sent: serve hung in the world map's regeneration. A
    square's first copy makes the world map's generator run."""
    session = os.path.join(scratch, "pipe")
    log = os.path.join(scratch, "pipe.log")
    shutil.rmtree(session, ignore_errors=True)
    if os.path.exists(log):
        os.remove(log)
    s = Service(a, session, log)
    first = s.ask([], timeout=3600)
    check(first.get("outcome") == "built", "pipe: the first build answers (%s)" % first.get("outcome"))
    if first.get("outcome") != "built":
        return
    ran = read(log).count("world map regenerated")
    made = copy_square(a.tree, "osrs243", a.world, "m50_50")
    try:
        answer = s.ask(made, timeout=300)
    finally:
        put_back_square(a.tree, a.world, made)
    check(answer.get("outcome") == "built",
          "pipe: a square's first copy answers within 300 s (%s, %.0f ms)" % (answer.get("outcome"), answer["ms"]))
    # Its client half holds the square: on Windows a folder listing kept from
    # the first build once answered for the edited maps list, and nothing of
    # index 5 was built.
    m = re.search(r"(\d+) client and", answer.get("message", ""))
    check(m and int(m.group(1)) > 0, "pipe: the square's generation holds a client group (%s)" % answer.get("message", ""))
    if answer.get("outcome") == "timeout":
        s.log.close()
    else:
        s.close()
    check(read(log).count("world map regenerated") > ran, "pipe: its world map generator ran (python started)")


CATCH_UP = 1  # DEVSTORE_REQUEST_CATCH_UP


def delta_text(session, generation):
    try:
        return read(os.path.join(session, "devstore", "gen", str(generation), "delta"))
    except OSError:
        return ""


def reverted(a, scratch):
    """A claim of state/listed.tsv outliving its generation (Windows, d2's
    function run, 2026-12-14): a trusted build lists a square's files (gen
    A); they are reverted outside the editor (a git checkout between two
    sessions); the next session's catch-up builds gen B without them; the
    same files are written again with the SAME bytes as at gen A and listed.
    The service once answered "holds the bytes the generation was built from:
    not built" for them, published a generation without the map group, and
    the verifier said mismatch."""
    session = os.path.join(scratch, "reverted")
    log = os.path.join(scratch, "reverted.log")
    shutil.rmtree(session, ignore_errors=True)
    if os.path.exists(log):
        os.remove(log)
    s = Service(a, session, log)
    s.ask([])
    made = copy_square(a.tree, "osrs243", a.world, "m50_50")
    try:
        first = s.ask(made)
        gen_a = s.current()
        check(first.get("outcome") == "built" and "square 50 50" in delta_text(session, gen_a),
              "reverted: the square's first copy builds generation %d with the square" % gen_a)
        s.close()
        # Reverted outside, between two sessions.
        put_back_square(a.tree, a.world, made)
        time.sleep(2.1)
        s = Service(a, session, log)
        caught = s.ask([], flags=CATCH_UP)
        gen_b = s.current()
        check(caught.get("outcome") == "built" and "square 50 50" in delta_text(session, gen_b),
              "reverted: the next session's catch-up builds generation %d without the copy" % gen_b)
        # The catch-up processed every asset index (their pack list moved)
        # and inherited their groups: their tables are a build from nothing's.
        rc, verdict = verify(a, session, log)
        check(verdict == "ok", "reverted: the catch-up's generation %d is a build from nothing (%s)" % (gen_b, verdict))
        # The same files again, byte for byte as at generation A.
        again = copy_square(a.tree, "osrs243", a.world, "m50_50")
        answer = s.ask(again)
        gen_c = s.current()
        delta = delta_text(session, gen_c)
        check(answer.get("outcome") == "built" and gen_c == gen_b + 1,
              "reverted: the copy made again with generation %d's bytes builds (%s)" % (gen_a, answer.get("outcome")))
        check("client-group 5 " in delta and "square 50 50" in delta,
              "reverted: generation %d holds the map group and the square" % gen_c)
        s.close()
        rc, verdict = verify(a, session, log)
        check(verdict == "ok", "reverted: generation %d is a build from nothing (%s)" % (gen_c, verdict))
    finally:
        put_back_square(a.tree, a.world, made)


def pulled(a, scratch):
    """The common case of a catch-up: content pulled (or checked out) while no
    editor ran, a maps pack list among what moved, and the editor opened: a
    fresh service's catch-up. Every asset index's statements moved, so every
    one is processed and its groups inherited; a table so made was once
    version 1 and unnamed where a build from nothing's is version 2, named."""
    session = os.path.join(scratch, "pulled")
    log = os.path.join(scratch, "pulled.log")
    shutil.rmtree(session, ignore_errors=True)
    if os.path.exists(log):
        os.remove(log)
    s = Service(a, session, log)
    s.ask([])
    s.close()
    made = copy_square(a.tree, "osrs243", a.world, "m50_50")  # what the pull brought
    try:
        s = Service(a, session, log)
        caught = s.ask([], flags=CATCH_UP)
        s.close()
        check(caught.get("outcome") == "built" and "square 50 50" in delta_text(session, s.current()),
              "pulled: the catch-up builds generation %d with the pulled square" % s.current())
        rc, verdict = verify(a, session, log)
        check(verdict == "ok", "pulled: generation %d is a build from nothing (%s)" % (s.current(), verdict))
    finally:
        put_back_square(a.tree, a.world, made)
        time.sleep(2.1)


def take_folder(tree):
    """This process's own, for as long as it lives: the content tree it edits
    and the sessions beside it. Two runs in one object directory deleted each
    other's sessions, and failed as if the service had lost them. The lock is
    the system's, so a run that is killed leaves none behind."""
    os.makedirs(os.path.dirname(tree), exist_ok=True)
    lock = open(tree + ".lock", "a+")
    try:
        if os.name == "nt":
            import msvcrt
            lock.seek(0)
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        print("devstore-serve: another run is using %s: wait for it, or give this one its own "
              "PLATFORM_OBJ_BASE" % os.path.dirname(tree), flush=True)
        sys.exit(2)
    return lock


def sync_tree(source, tree):
    """A private copy of the content tree: with rsync where there is one,
    else what is new or differs by size or time is copied and what the source
    lacks removed."""
    if os.name != "nt" and shutil.which("rsync"):
        os.makedirs(tree, exist_ok=True)
        subprocess.check_call(["rsync", "-a", "--delete", source + "/", tree + "/"])
        return
    seen = set()
    for root, dirs, files in os.walk(source):
        rel = os.path.relpath(root, source)
        os.makedirs(os.path.join(tree, rel), exist_ok=True)
        for name in files:
            src = os.path.join(root, name)
            dst = os.path.join(tree, rel, name)
            seen.add(os.path.normcase(os.path.normpath(dst)))
            a, b = os.stat(src), (os.stat(dst) if os.path.exists(dst) else None)
            if not b or a.st_size != b.st_size or int(a.st_mtime) != int(b.st_mtime):
                shutil.copy2(src, dst)
    for root, dirs, files in os.walk(tree):
        for name in files:
            dst = os.path.join(root, name)
            if os.path.normcase(os.path.normpath(dst)) not in seen:
                os.remove(dst)


def sequence(a, scratch):
    """The editor's sequence d2 ran on the real path, each step verified:
    first build; nothing; one .rs2 edited; the same .rs2 edited back (the
    scripts-only scope); a spawn added; the spawn removed; one field of an
    npc; a square the world copies for the first time, changed; a
    clientscript edited after that copy reloaded the layout."""
    session = os.path.join(scratch, "sequence")
    log = os.path.join(scratch, "sequence.log")
    shutil.rmtree(session, ignore_errors=True)
    if os.path.exists(log):
        os.remove(log)
    s = Service(a, session, log)
    s.ask([])
    rs2 = os.path.join(a.tree, SCRIPT)
    spawn = os.path.join(a.tree, SPAWN)
    original_rs2 = read(rs2)
    original_spawn = read(spawn)
    steps = []

    def step(name, changed, scope="everything"):
        answer = s.ask(changed, scope=scope)
        steps.append((name, answer.get("outcome")))
        if answer.get("outcome") == "built":
            rc, verdict = verify(a, session, log)
            check(verdict == "ok", "sequence: after %s, generation %d is a build from nothing (%s)"
                  % (name, s.current(), verdict))
        else:
            check(answer.get("outcome") == "no-change", "sequence: %s changes nothing (%s)" % (name, answer.get("outcome")))

    step("nothing", [])
    edit(a.tree, SCRIPT, r'There is no room for another instance just now[^"]*"',
         'There is no room for another instance just now (sequence)."')
    step("an .rs2 edit", [SCRIPT])
    write(rs2, original_rs2)
    time.sleep(2.1)
    step("the .rs2 edited back (scripts only)", [SCRIPT], scope="scripts")
    write(spawn, original_spawn.replace("==== NPC ====\n", "==== NPC ====\nthistle_elder                                 4688  3659 0\n", 1))
    time.sleep(2.1)
    step("a spawn added", [SPAWN])
    write(spawn, original_spawn)
    time.sleep(2.1)
    step("the spawn removed", [SPAWN])
    v = "25" if "\nrecol1d=24\n" in read(os.path.join(a.tree, NPC)) else "24"
    edit(a.tree, NPC, r"\nrecol1d=\d+\n", "\nrecol1d=%s\n" % v)
    step("an npc field", [NPC])
    made = copy_square(a.tree, "osrs243", a.world, "m50_50")
    step("a square's first copy, changed", made)
    # The copy reloaded the layout (5_maps.pack moved): the clientscript
    # compile's state, kept by the ctx pointer, must not be the closed one's.
    cs2 = os.path.join(a.tree, CLIENTSCRIPT)
    original_cs2 = read(cs2)
    edit(a.tree, CLIENTSCRIPT, r"return\(5\);", "return(4);")
    try:
        step("a clientscript edit after the layout's reload", [CLIENTSCRIPT])
    finally:
        write(cs2, original_cs2)
    s.close()
    # Put the tree back for whatever runs next on it.
    put_back_square(a.tree, a.world, made)


# The labelled revision's files the refused case edits, found by its lists
# (tools/world_lists.py find): a loc record file and a spawn file.
REFUSED_LOC_SPEC = "general/flower.loc"
REFUSED_SPAWN_SPEC = "area_quidamortem/quidamortem.spawn"


def refused(a, scratch):
    """A labelled revision's session (--world osrs243): its client is Jagex's
    cache, so a hand client edit is refused by the build in a sentence naming
    the record and the key, and nothing is published. The service stays up and
    the next build is right: the refused build once left its memo behind, and
    the server's builder pointing into the layout it freed."""
    REFUSED_LOC = world_lists.find(a.tree, "osrs243", REFUSED_LOC_SPEC)
    REFUSED_SPAWN = world_lists.find(a.tree, "osrs243", REFUSED_SPAWN_SPEC)
    session = os.path.join(scratch, "refused")
    log = os.path.join(scratch, "refused.log")
    shutil.rmtree(session, ignore_errors=True)
    if os.path.exists(log):
        os.remove(log)
    loc = os.path.join(a.tree, REFUSED_LOC)
    spawn = os.path.join(a.tree, REFUSED_SPAWN)
    loc_text = read(loc)
    spawn_text = read(spawn)
    s = Service(a, session, log)
    first = s.ask([])
    check(first.get("outcome") == "built", "refused: the first build answers (%s)" % first.get("outcome"))
    base = s.current()
    try:
        # One build published first, so the service holds its server builder.
        write(spawn, spawn_text + "man 3211 3233 0\n")
        time.sleep(2.1)
        check(s.ask([REFUSED_SPAWN]).get("outcome") == "built" and s.current() == base + 1,
              "refused: a spawn row builds generation %d" % (base + 1))
        edit(a.tree, REFUSED_LOC, r"(\[blueflower\]\n(?:[^\[\n].*\n)*?name=).*", lambda m: m.group(1) + "Refused flower")
        answer = s.ask([REFUSED_LOC])
        message = answer.get("message", "")
        check(answer.get("outcome") == "failed" and s.current() == base + 1,
              "refused: a client edit publishes nothing (%s)" % answer.get("outcome"))
        check("loc blueflower (id " in message and "`name`" in message and "make this change in a world" in message,
              "refused: the answer names the record and the key: %s" % message)
        write(loc, loc_text)
        write(spawn, spawn_text)
        time.sleep(2.1)
        answer = s.ask([REFUSED_LOC, REFUSED_SPAWN])
        check(answer.get("outcome") == "built" and s.current() == base + 2,
              "refused: put back, the same service builds (%s: %s)" % (answer.get("outcome"), answer.get("message", "")))
        s.close()
        rc, verdict = verify(a, session, log)
        check(verdict == "ok", "refused: generation %d is a build from nothing (%s)" % (s.current(), verdict))
    finally:
        write(loc, loc_text)
        write(spawn, spawn_text)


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
    ap.add_argument("--only", default="", help="sequence: the editor's sequence alone; pipe: a generator "
                    "under a service whose stdin is a pipe; pulled: a catch-up after content was pulled; reverted: files "
                    "reverted between sessions; catch-up: both; refused: a labelled revision's client edit (--world osrs243)")
    ap.add_argument("--sync-from", default="", help="first make --tree a copy of this content tree")
    a = ap.parse_args()
    a.tree = os.path.abspath(a.tree)
    held = take_folder(a.tree)  # noqa: F841  (held to the end of the run)
    if a.sync_from:
        sync_tree(os.path.abspath(a.sync_from), a.tree)
    # The thistle files are torirs's; refused edits osrs243's own records
    # (refused() finds them) and names none of these.
    if a.only != "refused":
        find_files(a.tree, a.world)
    session = os.path.join(os.path.abspath(a.scratch), "session")
    log = os.path.join(os.path.abspath(a.scratch), "serve.log")
    shutil.rmtree(session, ignore_errors=True)
    os.makedirs(a.scratch, exist_ok=True)
    if os.path.exists(log):
        os.remove(log)
    started = time.time()
    scratch = os.path.abspath(a.scratch)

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

    if a.only in ("sequence", "pipe", "reverted", "pulled", "refused"):
        {"sequence": sequence, "pipe": pipe, "reverted": reverted, "pulled": pulled, "refused": refused}[a.only](a, scratch)
        print("devstore-serve: %d checks, %d failed (%.0f s)" % (checks, failed, time.time() - started), flush=True)
        return 1 if failed else 0
    if a.only == "catch-up":
        pulled(a, scratch)
        reverted(a, scratch)
        print("devstore-serve: %d checks, %d failed (%.0f s)" % (checks, failed, time.time() - started), flush=True)
        return 1 if failed else 0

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

    # 5. The editor's sequence, verified after every step.
    sequence(a, scratch)
    # 6. Content pulled while no editor ran; files reverted between sessions,
    #    then written again.
    pulled(a, scratch)
    reverted(a, scratch)
    print("devstore-serve: %d checks, %d failed (%.0f s)" % (checks, failed, time.time() - started), flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
