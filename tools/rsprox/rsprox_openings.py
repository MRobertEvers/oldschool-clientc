#!/usr/bin/env python3
"""What Jagex sends when a main screen opens, against what our scripts send.

Written 2026-12-31, after the bank had been 331 px tall for five months. Every
recorded opening (4,953 of 4,955) sends toplevel_mainmodal_background(-1, -2)
just before the mount; ours sent nothing, and no tool or test asked. Nobody
compares a screen that "works", so this compares all of them.

  gather        read every transcript in ~/.rsprox-index-cache, write the table
                tools/rsprox/screen_openings.tsv (about 15 s)
  show <iface>  what its openings send, and how often
  check         the table against the content tree; exit 1 on a new difference

`check` has two rules:

  shape    the (colour, trans) of toplevel_mainmodal_background / _open sent
           before the mount is the recorded one. A script that names none is
           sent (-1, -1) by the server (ToriRSServer_SendIfOpensub).
  packets  what at least 80% of an interface's openings send in the same tick --
           a clientscript, a synth, the interface's own if_setevents / if_set*,
           an inventory -- is named by the script that opens it, by what that
           script calls, by its direct callers, or by the server's C.

The packet rule reads source text. It finds what is never named; it does not
prove that what is named is sent, or sent with the right values. For one screen
done properly use wirelog_tells.py on a scriptrun.

A difference that stays has a row in tools/rsprox/screen_openings_known.tsv:
  interface <TAB> kind <TAB> key <TAB> verdict <TAB> note
(a * in the kind or the key matches anything) with the verdict `open` (we lack it: a defect), or `ours` (we send it in a way
the source text does not show; the note says where). A row that matches nothing
any more fails too, so the list only ever holds what is true.
"""
import collections
import fnmatch
import glob
import multiprocessing
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CONTENT = os.path.join(ROOT, "OSRS-Content", "osrs-content")
CACHE = os.path.expanduser("~/.rsprox-index-cache")
TABLE = os.path.join(ROOT, "tools", "rsprox", "screen_openings.tsv")
KNOWN = os.path.join(ROOT, "tools", "rsprox", "screen_openings_known.tsv")

SLOTS = {"mainmodal", "sidemodal", "floater", "maincrm"}
SHAPE_SCRIPTS = {917, 2524}
DEFAULT_SHAPE = "-1, -1"
RELIABLE = 0.8
# Sent every few ticks or after every screen, not by the opening: stat, run,
# spec and prayer timers, raid timers, music text, the chatbox background, pvp level.
NOISE_SCRIPTS = {2379, 3954, 3932, 4517, 4518, 4704, 4716, 4717, 4721, 4722, 828, 5224, 1508, 2914, 6580}
COMPONENT_KINDS = {"if_sethide", "if_settext", "if_setobject", "if_setmodel", "if_setmodel_v2",
                   "if_setanim", "if_setcolour", "if_setposition"}
LINE = re.compile(r"^\s*\[([a-z0-9_]+)\]\s?(.*)")


# ---------------------------------------------------------------- recordings

def packet(kind, body):
    """(kind, key, value) of a packet an opening may be made of, or None."""
    if kind == "runclientscript":
        m = re.match(r"id=(\S+) \((\d+)\)", body)
        values = re.search(r"values=\[(.*)\]\s*$", body)
        return ("clientscript", "%s:%s" % (m.group(2), m.group(1)), values.group(1) if values else "") if m else None
    if kind == "synth_sound":
        m = re.search(r"id=(?:(\S+) \()?(\d+)", body)
        return ("synth", m.group(2), "") if m else None
    if kind.startswith("if_setevents"):
        m = re.match(r"com=(\S+) .*?start=(-?\d+), end=(-?\d+), events=\[(.*)\]", body)
        return ("if_setevents", m.group(1), "%s..%s %s" % m.group(2, 3, 4)) if m else None
    if kind in COMPONENT_KINDS:
        m = re.match(r"com=(\S+) \(\S+\),? ?(.*)", body)
        return (kind, m.group(1), m.group(2)) if m else None
    if kind.startswith("update_inv_full"):
        m = re.search(r"id=(\S+) \(", body)
        return ("inv", m.group(1), "") if m else None
    return None


def scan(path):
    """The openings of one transcript: (interface, packets of the tick, index of the mount)."""
    out, tick, mounts = [], [], []

    def close():
        for index, name in mounts:
            out.append((name, [p for p in tick[:index] if p], [p for p in tick[index:] if p]))

    with open(path, errors="replace") as f:
        for line in f:
            if not line[:1].isspace():
                close()
                tick, mounts = [], []
                continue
            m = LINE.match(line)
            if not m:
                continue
            kind, body = m.groups()
            if kind == "if_opensub":
                o = re.match(r"com=\S+?:(\w+) \(.*?\), id=(\w+) \(\d+\)", body)
                if o and o.group(1) in SLOTS:
                    mounts.append((len(tick), o.group(2)))
            tick.append(packet(kind, body))
    close()
    return os.path.basename(path), out


def gather():
    paths = {}
    for variant in ("home-all", "home-bas", "home-wire", "home-default"):  # the last one wins
        for p in glob.glob(os.path.join(CACHE, variant, ".rsprox/binary/archive/idx*.txt")):
            paths[os.path.basename(p)] = p
    if not paths:
        sys.exit("no transcripts under %s: transcribe some with rsprox_index.py get" % CACHE)
    opens, sessions = collections.Counter(), collections.defaultdict(set)
    shapes = collections.defaultdict(collections.Counter)
    seen = collections.defaultdict(collections.Counter)
    values = collections.defaultdict(collections.Counter)
    with multiprocessing.Pool(min(6, os.cpu_count() or 1)) as pool:
        for name, found in pool.imap_unordered(scan, sorted(paths.values()), 8):
            for iface, before, after in found:
                opens[iface] += 1
                sessions[iface].add(name)
                told = [v for k, key, v in before
                        if k == "clientscript" and int(key.split(":")[0]) in SHAPE_SCRIPTS]
                shapes[iface][told[-1] if told else "none"] += 1
                once = {}
                for kind, key, value in before + after:
                    if kind == "clientscript" and int(key.split(":")[0]) in NOISE_SCRIPTS | SHAPE_SCRIPTS:
                        continue
                    if (kind.startswith("if_")) and not key.startswith(iface + ":"):
                        continue
                    once.setdefault((kind, key), value)
                for k, value in once.items():
                    seen[iface][k] += 1
                    values[(iface,) + k][value] += 1
    rows = []
    for iface in sorted(opens):
        n, s = opens[iface], len(sessions[iface])
        for shape, c in sorted(shapes[iface].items(), key=lambda x: (-x[1], x[0])):
            rows.append((iface, n, s, "shape", shape, c, ""))
        if n < 2:
            continue
        for (kind, key), c in sorted(seen[iface].items()):
            if c >= RELIABLE * n:
                top = min(values[(iface, kind, key)].items(), key=lambda x: (-x[1], x[0]))[0]
                rows.append((iface, n, s, kind, key, c, top[:160].replace("\t", " ")))
    with open(TABLE, "w") as f:
        f.write("# Written by tools/rsprox/rsprox_openings.py gather, from %d transcripts. Not edited by hand.\n"
                "# interface\topenings\tsessions\tkind\tkey\tseen in\tmost common value\n" % len(paths))
        for r in rows:
            f.write("\t".join(map(str, r)) + "\n")
    print("%d transcripts, %d openings of %d interfaces -> %s" % (
        len(paths), sum(opens.values()), len(opens), os.path.relpath(TABLE, ROOT)))


def table():
    rows = []
    with open(TABLE) as f:
        for line in f:
            if not line.startswith("#"):
                c = line.rstrip("\n").split("\t")
                rows.append((c[0], int(c[1]), int(c[2]), c[3], c[4], int(c[5]), c[6]))
    return rows


def show(iface):
    rows = [r for r in table() if r[0] == iface]
    if not rows:
        sys.exit("no recorded opening of %s" % iface)
    print("%s: %d openings in %d sessions" % (iface, rows[0][1], rows[0][2]))
    for _, n, _, kind, key, c, value in rows:
        print("  %5d/%-5d %-16s %s%s" % (c, n, kind, key, "  = " + value if value else ""))


# ---------------------------------------------------------------- our scripts

class Content:
    OPEN = re.compile(r"if_open(?:main|main_side)\((\w+)(?:,\s*(\w+))?|if_opensub\(\s*\w+:(\w+)\s*,\s*(\w+)")
    SHAPE = re.compile(r"runclientscript\*?\((?:2524|917)\)\(([^)]*)\)")

    def __init__(self):
        constants, self.body, self.where = {}, {}, {}
        for p in glob.glob(CONTENT + "/scripts/**/*.constant", recursive=True):
            for line in open(p, errors="replace"):
                m = re.match(r"\^(\w+)\s*=\s*(.*?)\s*(?://.*)?$", line)
                if m:
                    constants[m.group(1)] = m.group(2)
        for p in sorted(glob.glob(CONTENT + "/scripts/**/*.rs2", recursive=True)):
            text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"),
                          open(p, errors="replace").read(), flags=re.S)
            current = None
            for number, line in enumerate(text.split("\n"), 1):
                line = re.sub(r"//.*", "", line)
                m = re.match(r"\[(\w+),([^\]]+)\]", line)
                if m:
                    current = m.groups()
                    self.where.setdefault(current, "%s:%d" % (os.path.relpath(p, CONTENT), number))
                    line = line[m.end():]
                if current:
                    self.body[current] = self.body.get(current, "") + line + "\n"
        for k, t in self.body.items():
            self.body[k] = re.sub(r"\^(\w+)", lambda m: constants.get(m.group(1), m.group(0)), t)
        self.opening = {}
        self.openers, self.callers = collections.defaultdict(set), collections.defaultdict(set)
        for k, t in self.body.items():
            for m in self.OPEN.finditer(t):
                for name in (m.group(1), m.group(2), m.group(4) if m.group(3) in SLOTS else None):
                    if name:
                        self.openers[name].add(k)
            for name in re.findall(r"[~@](\w+)", t):
                self.callers[name].add(k)
        self.c = "".join(open(p, errors="replace").read()
                         for p in glob.glob(ROOT + "/src/torirsserver/*.c") if "selftest" not in p)
        self.synths = {}
        for line in open(CONTENT + "/pack/osrs243/4_soundeffects.pack", errors="replace"):
            m = re.match(r"(\d+)=(\w+)", line)
            if m:
                self.synths[m.group(1)] = m.group(2)

    def closure(self, block, depth, seen):
        if block in seen or block not in self.body:
            return ""
        seen.add(block)
        text = self.body[block]
        if depth:
            for name in re.findall(r"~(\w+)", self.body[block]):
                text += self.closure(("proc", name), depth - 1, seen)
            for name in re.findall(r"@(\w+)", self.body[block]):
                text += self.closure(("label", name), depth - 1, seen)
        return text

    def opening_text(self, iface):
        seen = set()
        text = self.closure(("proc", "if_opened_" + iface), 4, seen)
        for block in sorted(self.openers[iface]):
            text += self.closure(block, 4, seen)
            for caller in sorted(self.callers.get(block[1], ())):
                text += self.closure(caller, 2, seen)
        return text

    def names(self, text, kind, key):
        if kind == "clientscript":
            number, name = key.split(":")
            return re.search(r"runclientscript\*?\(\s*(%s|%s)\s*\)" % (number, re.escape(name)), text) \
                or re.search(r"Clientscript\w*\([^;]*\b%s\b" % number, self.c)
        if kind == "synth":
            return re.search(r"\b(%s|%s)\b" % (key, self.synths.get(key, key)), text)
        return re.search(r"(?<![\w:])%s(?!\w)" % re.escape(key), text) or '"%s"' % key in self.c

    def shapes(self, iface):
        """(where, shape) of each place that mounts `iface` in the main modal."""
        for block in sorted(self.openers[iface]):
            text, used = self.body[block], 0
            for m in self.OPEN.finditer(text):
                if not m.group(1) and m.group(3) != "mainmodal":
                    continue
                # A mount uses up the shape before it, in the server too.
                told, used = self.SHAPE.findall(text[used:m.start()]), m.end()
                if iface in (m.group(1), m.group(4)):
                    yield self.where[block], re.sub(r"\s*,\s*", ", ", told[-1].strip()) if told else DEFAULT_SHAPE


def check():
    content, rows = Content(), table()
    known, used = [], set()
    with open(KNOWN) as f:
        for number, line in enumerate(f, 1):
            if line.strip() and not line.startswith("#"):
                c = line.rstrip("\n").split("\t")
                if len(c) != 5 or c[3] not in ("open", "ours") or not c[4]:
                    sys.exit("%s:%d: interface, kind, key, open|ours, note" % (KNOWN, number))
                known.append((number, c))
    differences, screens, checked = [], set(), set()
    for iface, n, _, kind, key, c, value in rows:
        if iface not in content.openers:
            continue
        screens.add(iface)
        if kind == "shape":
            if iface in checked:
                continue  # the rows are in order of count: the first is the rule
            checked.add(iface)
            for where, ours in sorted(set(content.shapes(iface))):
                if key != "none" and ours != key:
                    differences.append((iface, kind, key, "%d/%d openings; %s sends (%s)" % (c, n, where, ours)))
        else:
            if iface not in content.opening:
                content.opening[iface] = content.opening_text(iface)
            if not content.names(content.opening[iface], kind, key):
                differences.append((iface, kind, key, "%d/%d openings%s" % (c, n, "; " + value[:90] if value else "")))
    new, still_open = [], 0
    for d in differences:
        for number, (iface, kind, key, verdict, _) in known:
            if iface == d[0] and fnmatch.fnmatchcase(d[1], kind) and fnmatch.fnmatchcase(d[2], key):
                used.add(number)
                still_open += verdict == "open"
                break
        else:
            new.append(d)
    for d in new:
        print("%s: %s %s -- recorded in %s" % d)
    stale = [(number, c) for number, c in known if number not in used]
    for number, c in stale:
        print("screen_openings_known.tsv:%d: %s %s %s matches no difference: delete the row" % (number, *c[:3]))
    print("%d screens we open have recordings; %d known rows, %d packets still open" % (
        len(screens), len(known), still_open))
    print("total %d" % (len(new) + len(stale)))
    return 1 if new or stale else 0


def main():
    verb = sys.argv[1] if len(sys.argv) > 1 else ""
    if verb == "gather":
        gather()
    elif verb == "show" and len(sys.argv) == 3:
        show(sys.argv[2])
    elif verb == "check":
        sys.exit(check())
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
