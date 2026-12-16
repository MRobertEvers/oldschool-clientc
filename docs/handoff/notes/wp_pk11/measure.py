#!/usr/bin/env python3
"""pk11 step 1: per world and type, the names the build's tables give (the
server line of 2_configs.server.pack, which is a superset of the client's)
against the records the type's .packsources files state."""
import os, re, sys

content = sys.argv[1]
worlds = sys.argv[2:] or ["osrs243", "osrs1", "torirs", "torirs_extras"]

LINE = re.compile(r"^\s*(\d+)\s*=\s*(\w+)\s*@\s*(.*)$")
EXCEPT = re.compile(r'except\("([^"]+)"\)')
HDR = re.compile(r"^\[([^\]]+)\]")


def table_lines(path):
    out = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for n, raw in enumerate(f, 1):
            s = raw.strip()
            if not s or s.startswith(("//", "#", ";")):
                continue
            s = s.split()[0]
            if "=" in s:
                i, name = s.split("=", 1)
                out.append((int(i), name, n))
            else:
                out.append((None, s, n))
    return out


def tables_of(world):
    pdir = os.path.join(content, "pack", world)
    srv = os.path.join(pdir, "2_configs.server.pack")
    types = {}
    with open(srv, encoding="utf-8") as f:
        for raw in f:
            m = LINE.match(raw)
            if not m:
                continue
            _, t, rest = m.groups()
            ex = set(EXCEPT.findall(rest))
            rest = EXCEPT.sub("", rest)
            files = [os.path.normpath(os.path.join(pdir, w)) for w in rest.split()]
            types[t] = (files, ex)
    return types


def records(world, t):
    lst = os.path.join(content, "pack", world, t + ".packsources")
    if not os.path.exists(lst):
        return None
    names = {}
    with open(lst, encoding="utf-8") as f:
        paths = [l.strip() for l in f if l.strip() and not l.strip().startswith(("//", "#", ";"))]
    for p in paths:
        full = os.path.join(content, p)
        with open(full, encoding="utf-8", errors="replace") as g:
            for n, raw in enumerate(g, 1):
                m = HDR.match(raw)
                if m:
                    names.setdefault(m.group(1), "%s:%d" % (p, n))
    return names


TSV = open(os.environ.get("TSV", "/dev/null"), "w")
for w in worlds:
    types = tables_of(w)
    print("== %s" % w)
    for t in sorted(set(types) | {f[:-12] for f in os.listdir(os.path.join(content, "pack", w)) if f.endswith(".packsources") and f not in ("script.packsources", "spawn.packsources")}):
        files, ex = types.get(t, ([], set()))
        names = {}
        pinned = unpinned = 0
        for path in files:
            for ident, name, n in table_lines(path):
                if os.path.normpath(path).endswith("all.%s.compack" % t) and name in ex:
                    continue
                if name in ex and "/configs/osrs" in path:
                    continue
                names.setdefault(name, (ident, os.path.relpath(path, content), n))
        recs = records(w, t)
        if recs is None:
            print("  %-10s tables %d, no packsources" % (t, len(names)))
            continue
        pinned = sum(1 for v in names.values() if v[0] is not None)
        no_rec = sorted(n for n in names if n not in recs)
        no_name = sorted(n for n in recs if n not in names)
        print("  %-10s table names %6d (pinned %6d, unpinned %5d)  records %6d  names-without-record %4d  records-without-name %4d"
              % (t, len(names), pinned, len(names) - pinned, len(recs), len(no_rec), len(no_name)))
        for n in no_rec:
            TSV.write("%s\t%s\tno_record\t%s\t%s:%d\t%s\n" % (w, t, n, names[n][1], names[n][2], names[n][0]))
        for n in no_name:
            TSV.write("%s\t%s\tno_name\t%s\t%s\t\n" % (w, t, n, recs[n]))
