#!/usr/bin/env python3
"""servcache_semantic_check.py: do two server caches give the server the same world?

Byte identity is too strict for a content change that moves where a value is
written (a band field the engine would seed anyway, a section that states
nothing the engine does not already hold). This boots the server's own content
loader on each cache pair (src/torirsserver/test/servcache_semantic.c: the
client record seeds, the `[default]` band, the record's section, the bindings'
side effects) and compares what the engine ends up holding, record by record
and field by field. Zero differences = the same behaviour.

    python3 tools/servcache_semantic_check.py A B --content <tree> [--dumper BIN]
        [--out DIR] [--samples N]

A and B are cache pairs (a directory holding client/ and server/, as
`torirspack build` writes them). --content is the ONE content tree both boots
read (the server reads its world tables there; the records come from the
caches). The dumper defaults to src/<objdir>_opt/servcache_semantic built by
`make -C src servcache-semantic`.

Prints each difference by kind (client section of a record, npc def field,
loc def, obj requirement, varp, inv, db table, symbol, spawn), with counts and
samples, and exits 1 when there is any; 0 and "0 differences" otherwise.
"""
import argparse
import collections
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

KIND_NAMES = {1: "underlay", 3: "idk", 4: "overlay", 5: "inv", 6: "loc", 8: "enum", 9: "npc",
              10: "obj", 11: "param", 12: "seq", 13: "spotanim", 14: "varbit", 16: "varp",
              19: "varc", 32: "hitsplat", 33: "healthbar", 34: "struct", 35: "mapelement",
              38: "dbrow", 39: "dbtable"}


def find_dumper():
    found = sorted(glob.glob(os.path.join(ROOT, "src", "*_opt", "servcache_semantic")) +
                   glob.glob(os.path.join(ROOT, "src", "*_opt", "servcache_semantic.exe")),
                   key=os.path.getmtime)
    return found[-1] if found else None


def dump(dumper, content, pair, out, log):
    env = dict(os.environ)
    env.pop("TORIRSSERVER_PACK_DIR", None)
    env["TORIRSSERVER_CONTENT"] = content
    with open(log, "w") as handle:
        rc = subprocess.call([dumper, content, os.path.join(pair, "client"),
                              os.path.join(pair, "server"), out],
                             stdout=handle, stderr=subprocess.STDOUT, env=env)
    if rc != 0:
        sys.exit("servcache_semantic_check: the dump of %s failed (rc %d; %s)" % (pair, rc, log))


def key_of(line):
    """(group, key, value): what a line is about, and what it says about it."""
    parts = line.split(" ")
    head = parts[0]
    if head == "rec":
        return ("record " + KIND_NAMES.get(int(parts[1]), "kind" + parts[1]),
                parts[1] + ":" + parts[2], " ".join(parts[3:]))
    if head == "eparam":
        kind, rec = parts[1].split(":", 1)
        return ("eparam " + kind, rec, " ".join(parts[2:]))
    if head in ("npcdef", "locdef", "locdef-orphan", "objreq", "varp", "inv", "dbtable"):
        if head == "varp" and parts[1] == "slots":
            return ("varp", "slots", " ".join(parts[2:]))
        return (head, parts[1], " ".join(parts[2:]))
    if head == "npcdefault":
        return ("npcdef", "[default]", " ".join(parts[2:]))
    if head == "sym":
        return ("symbol", parts[1] + ":" + parts[2], " ".join(parts[3:]))
    if head == "spawn":
        return ("spawn " + parts[1], parts[2], " ".join(parts[3:]))
    return (head, parts[1] if len(parts) > 1 else "", " ".join(parts[2:]))


def load(path):
    table = collections.OrderedDict()
    with open(path, encoding="latin-1") as handle:
        for line in handle:
            line = line.rstrip("\n")
            if not line:
                continue
            group, key, value = key_of(line)
            table[(group, key)] = value
    return table


def fields(group, value):
    """`hp 10 att 1 ...` -> {hp: 10, att: 1, ...} for a field-by-field report;
    `14=4 436=1` (eparam) -> {14: 4, 436: 1}; a record hash has no fields."""
    if group.startswith("record"):
        return {"bytes": value}
    if group.startswith("eparam"):
        return dict(w.split("=", 1) for w in value.split(" ") if "=" in w)
    words = value.split(" ")
    out = collections.OrderedDict()
    name = None
    for word in words:
        if name is None or (not word.lstrip("-").isdigit() and "=" not in word and "," not in word
                            and ":" not in word):
            name = word
            out.setdefault(name, [])
        else:
            out[name].append(word)
    return {k: " ".join(v) for k, v in out.items()}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--content", required=True)
    ap.add_argument("--dumper")
    ap.add_argument("--out")
    ap.add_argument("--samples", type=int, default=8)
    args = ap.parse_args()

    dumper = args.dumper or find_dumper()
    if not dumper or not os.path.exists(dumper):
        sys.exit("servcache_semantic_check: no dumper: run `make -C src servcache-semantic` "
                 "or pass --dumper")
    out = args.out or os.path.join(os.path.dirname(os.path.abspath(args.b)), "semantic")
    os.makedirs(out, exist_ok=True)
    da, db = os.path.join(out, "a.dump"), os.path.join(out, "b.dump")
    dump(dumper, args.content, args.a, da, os.path.join(out, "a.log"))
    dump(dumper, args.content, args.b, db, os.path.join(out, "b.log"))
    ta, tb = load(da), load(db)

    by_group = collections.OrderedDict()
    field_counts = collections.defaultdict(collections.Counter)
    for key in list(ta.keys()) + [k for k in tb.keys() if k not in ta]:
        va, vb = ta.get(key), tb.get(key)
        if va == vb:
            continue
        group, rec = key
        by_group.setdefault(group, []).append((rec, va, vb))
        if va is not None or vb is not None:
            fa, fb = fields(group, va or ""), fields(group, vb or "")
            for name in list(fa) + [n for n in fb if n not in fa]:
                if fa.get(name) != fb.get(name):
                    field_counts[group][name] += 1

    total = sum(len(v) for v in by_group.values())
    groups = collections.Counter(k[0] for k in ta)
    print("servcache_semantic_check: %s vs %s: %d lines vs %d (%s)" % (
        args.a, args.b, len(ta), len(tb),
        ", ".join("%s %d" % (g, n) for g, n in sorted(groups.items()))))
    for group, rows in by_group.items():
        print("  %s: %d record(s) differ" % (group, len(rows)))
        if field_counts[group]:
            print("    fields: " + ", ".join("%s %d" % (n, c)
                                             for n, c in field_counts[group].most_common()))
        for rec, va, vb in rows[:args.samples]:
            print("    %s" % rec)
            print("      a: %s" % (va if va is not None else "(absent)"))
            print("      b: %s" % (vb if vb is not None else "(absent)"))
    print("servcache_semantic_check: %d difference(s)" % total)
    return 1 if total else 0


if __name__ == "__main__":
    sys.exit(main())
