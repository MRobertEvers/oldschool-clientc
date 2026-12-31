#!/usr/bin/env python3
"""Plays one recording to two clients and compares their state after every server tick, by the digests
that each prints (v4/compare/digest.h). Names the first tick that differs, the domains, and the items.

    v4/tools/compare.py v3 v3 --recording idx4683.bin
    v4/tools/compare.py v3 "v4/build/mine/torirs4 --replay {recording} ..." --domains varps,invs,stats
    v4/tools/compare.py v3 v3 --recording all            every one of v4/compare/recordings.txt
    v4/tools/compare.py a.log b.log [--dumps a.dump b.dump]

A side is `v3` (the reference, v4/tools/build_v3_reference.sh makes it), a log that was written before,
or a command, run in the repository, in which {recording} is the file. A command is run with
SDL_*DRIVER=dummy and TORIRS_WINDOW_HIDDEN=1, and once more after a difference, with
    TORIRS_DIGEST_DUMP=<file>  TORIRS_DIGEST_DUMP_TICK=<T>  TORIRS_DIGEST_LAST_TICK=<T>
which ask for the dump of tick T, and for an end there. A client that knows them not shows no items.

A tick that one side lacks is a difference, and so is a client that ends badly. Without --domains, those
that both sides print are compared, and the others are named. Exit 0: at least one tick was compared and
all were equal. 1: not. 2: it could not be run.

v3's log of a recording is kept (v4/build/compare/v3) and read again until the reference is built anew;
--fresh runs v3 all the same. v3 against v3 always runs both.

Logs and dumps go to v4/build/compare. They hold what players wrote: they stay on this machine.
"""
import argparse, os, queue, re, shlex, shutil, subprocess, sys, threading, time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
REFERENCE = os.path.join(ROOT, "build", "v3_reference")
OUT = os.path.join(ROOT, "v4", "build", "compare")
FOUND_IN = ("~/.rsprox/binary/archive", "~/.rsprox-index-cache/bin")
# A domain's items in a dump: the first word of the line, and how many words name the item.
ITEMS = {
    "varps": {"varp": 2, "varplong": 2},
    "varserv": {"varserv": 2},
    "invs": {"inv": 4},
    "stats": {"stat": 2},
    "ui": {"ui": 2, "uiopen": 2},
    "cs2": {"varc": 2, "varcstr": 2, "varclong": 2},
    "players": {"player": 2},
    "ptable": {"ptable": 2},
    "npcs": {"npc": 2},
    "zones": {"loc": 4, "obj": 3},
    "scene": {"scene": 1, "instance": 3},
}
LINE = re.compile(r"replay: digest tick=(\d+)((?: \w+=[0-9a-f]{16})*)")
SILENT_S = 60  # no digest for so long: the client is stuck


def digest_of(line):
    m = LINE.search(line)
    return m and (int(m.group(1)), dict(p.split("=") for p in m.group(2).split()))


def find(name):
    for where in ("",) + FOUND_IN:
        path = os.path.join(os.path.expanduser(where), name)
        if os.path.isfile(path):
            return os.path.abspath(path)
    sys.exit("compare: no recording %s in %s" % (name, " or ".join(FOUND_IN)))


def the_set():
    with open(os.path.join(ROOT, "v4", "compare", "recordings.txt"), encoding="utf-8") as f:
        return [l.split()[0] for l in f if l.strip() and not l.startswith("#")]


class Side:
    """One client, or its log: ticks in order, None at the end."""

    def __init__(self, what, letter, recording, out, ask, keep=False):
        self.can_run, self.keep = not os.path.isfile(what), None
        if keep and what == "v3" and recording:
            self.keep = os.path.join(OUT, "v3", os.path.basename(recording) + ".log")
            os.makedirs(os.path.dirname(self.keep), exist_ok=True)
            binary = os.path.join(REFERENCE, "src", "torirs_ref")
            if keep != "fresh" and all(map(os.path.exists, (self.keep, binary))) and \
                    os.path.getmtime(self.keep) > os.path.getmtime(binary):
                what = self.keep
        self.name = "%s (%s)" % (letter, "v3" if what == "v3" else "log" if os.path.isfile(what) else "command")
        self.lines, self.process, self.began = None, None, time.time()
        if os.path.isfile(what):
            self.lines = open(what, encoding="utf-8", errors="replace")
            return
        if not recording:
            sys.exit("compare: a client needs --recording")
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", TORIRS_WINDOW_HIDDEN="1", **ask)
        cwd = ROOT
        if what == "v3":
            cwd = REFERENCE
            binary = os.path.join(REFERENCE, "src", "torirs_ref")
            if not os.path.exists(binary):
                sys.exit("compare: no reference; run v4/tools/build_v3_reference.sh")
            argv = [binary, "--manifest", "manifests/manifest_osrs243_replay.ini", "--soft3d", "--unlocked",
                    "--replay-digest", "--replay", recording]
            # Its own settings, new ones each time: a script asks for the volumes and the window's class.
            prefs = os.path.join(out, letter + ".prefs.ini")
            if os.path.exists(prefs):
                os.unlink(prefs)
            env.update(TORIRS_PLUGINS="0", TORIRS_PREFS=prefs, TORIRS_MAX_FRAMES="2000000000")
        else:
            env.setdefault("TORIRS_PLUGINS", "none")  # they write into the chat, and v3 has none here
            argv = [a.replace("{recording}", recording) for a in shlex.split(what)]
        try:
            self.process = subprocess.Popen(argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                            stderr=subprocess.STDOUT)
        except OSError as e:
            sys.exit("compare: %s: %s" % (argv[0], e))
        self.log_path = os.path.join(out, letter + ".log")
        self.ticks = queue.Queue()
        threading.Thread(target=self.read, args=(self.process.stdout,), daemon=True).start()

    def read(self, pipe):
        with open(self.log_path, "wb") as log:
            for raw in pipe:
                log.write(raw)
                tick = digest_of(raw.decode("utf-8", "replace"))
                if tick:
                    self.ticks.put(tick)
        self.ticks.put(None)

    def next(self):
        if self.lines:
            for line in self.lines:
                tick = digest_of(line)
                if tick:
                    return tick
            return None
        try:
            return self.ticks.get(timeout=SILENT_S)
        except queue.Empty:
            print("compare: %s printed no digest for %d s: stopped" % (self.name, SILENT_S))
            return None

    def end(self):
        """What was wrong with its end, or None. Stops it if it runs still."""
        if not self.process:
            return None
        try:
            code = self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.stop()
            return "did not end after its last tick"
        if self.keep and not code:
            shutil.copyfile(self.log_path, self.keep + ".new%d" % os.getpid())
            os.replace(self.keep + ".new%d" % os.getpid(), self.keep)  # whole, or not at all
        return "ended with exit code %d" % code if code else None

    def stop(self):
        if self.process and self.process.poll() is None:
            self.process.kill()
            self.process.wait()


def items(path, domains):
    found = {}
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            words = line.rstrip("\n").split(" ")
            for d in domains:
                n = ITEMS[d].get(words[0])
                if n:
                    found.setdefault((d, " ".join(words[:n])), []).append(words[n:])
    return {k: sorted(v) for k, v in found.items()}


def show_items(dumps, domains, limit):
    a, b = (items(p, domains) for p in dumps)
    if a is None or b is None:
        print("    no dump from %s: its items are not known" % ("either" if a is b else "A" if a is None else "B"))
        return
    for d in domains:
        keys = sorted(k for k in set(a) | set(b) if k[0] == d and a.get(k) != b.get(k))
        if not keys:
            print("    %s: no item in the dumps differs; it is a count or an order" % d)
        for k in keys[:limit]:
            x, y = a.get(k), b.get(k)
            if x and y and len(x) == len(y) == 1 and len(x[0]) == len(y[0]):  # only what differs
                pairs = [(p, q) for p, q in zip(x[0], y[0]) if p != q and not p.startswith("hash=")]
                x, y = [[p for p, _ in pairs]], [[q for _, q in pairs]]
            say = lambda v: " | ".join(" ".join(i) for i in v)[:160] if v else "none"
            print("    %s: A %s   B %s" % (k[1], say(x), say(y)))
        if len(keys) > limit:
            print("    %s: %d items differ in all" % (d, len(keys)))


def compare(args, recording):
    out = os.path.join(OUT, os.path.basename(recording) if recording else "logs")
    os.makedirs(out, exist_ok=True)
    keep = (args.a == "v3") != (args.b == "v3") and ("fresh" if args.fresh else "kept")
    sides = [Side(w, l, recording, out, {}, keep) for w, l in ((args.a, "A"), (args.b, "B"))]
    ticks, differs, tick, used, only, renamed = 0, None, 0, [], set(), 0
    try:
        while differs is None:
            a, b = sides[0].next(), sides[1].next()
            if a is None and b is None:
                break
            if a is None or b is None or a[0] != b[0]:
                lacks = 0 if a is None or (b and b[0] < a[0]) else 1
                tick = (b if lacks == 0 else a)[0]
                print("compare: tick %d: %s has none" % (tick, sides[lacks].name))
                differs = []
                break
            tick = a[0]
            used = args.domains or [d for d in ITEMS if d in a[1] and d in b[1]]
            only |= set(a[1]) ^ set(b[1])
            differs = [d for d in used if d not in a[1] or a[1][d] != b[1].get(d)]
            if "ui" in differs and "uiplace" in a[1] and a[1]["uiplace"] == b[1].get("uiplace"):
                differs.remove("ui")  # the same interface, whose nodes were made in another order (digest.h)
                renamed += 1
            differs = differs or None
            ticks += differs is None
        if differs is None:
            for s in sides:
                wrong = s.end()
                if wrong:
                    print("compare: %s %s" % (s.name, wrong))
                    differs = []
    finally:
        for s in sides:
            s.stop()
    if differs:
        print("compare: tick %d differs in: %s" % (tick, " ".join(differs)))
        dumps = args.dumps
        if not dumps and all(s.can_run for s in sides):
            dumps = [os.path.join(out, l + ".dump") for l in "AB"]
            for p in dumps:
                if os.path.exists(p):
                    os.unlink(p)
            again = [Side(w, l, recording, out, {"TORIRS_DIGEST_DUMP": p, "TORIRS_DIGEST_DUMP_TICK": str(tick),
                                                 "TORIRS_DIGEST_LAST_TICK": str(tick)})
                     for w, l, p in zip((args.a, args.b), "AB", dumps)]
            for s in again:
                t = s.next()
                while t and t[0] < tick:
                    t = s.next()
                s.end()
        if dumps:
            show_items(dumps, differs, args.items)
    if renamed:
        print("compare: in %d ticks `ui` was equal by the nodes' places only, not by their ids (digest.h)" % renamed)
    ok = ticks > 0 and differs is None
    skipped = sorted(only - set(used) - {"uiplace"})
    print("compare: %s%s: %d ticks compared, %s [%s]%s, %.1f s" % (
        os.path.basename(recording) + ": " if recording else "", "EQUAL" if ok else "NOT EQUAL", ticks,
        "all equal" if ok else "equal before that" if ticks else "none equal", " ".join(used),
        "; only one side has: " + " ".join(skipped) if skipped else "", time.time() - sides[0].began))
    return ok


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("a")
    p.add_argument("b")
    p.add_argument("--recording", action="append", default=[], help="a file name, a path, or `all`")
    p.add_argument("--domains", type=lambda s: s.split(","), help="compare only these, and demand them of both sides")
    p.add_argument("--dumps", nargs=2, metavar=("A", "B"), help="with two logs: the dumps of the tick that differs")
    p.add_argument("--fresh", action="store_true", help="run v3, do not read its kept log")
    p.add_argument("--items", type=int, default=12, help="how many items a domain to show")
    args = p.parse_args()
    for d in args.domains or ():
        if d not in ITEMS:
            p.error("no domain %s; there are: %s" % (d, " ".join(ITEMS)))
    names = [n for r in args.recording for n in (the_set() if r == "all" else [r])]
    results = [compare(args, r) for r in ([find(n) for n in names] or [None])]
    if len(results) > 1:
        print("compare: %d of %d recordings equal" % (sum(results), len(results)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
