#!/usr/bin/env python3
"""Every param a client does not get, stated `server_param` (the owner's rule).

    python3 tools/server_param_convert.py --content <tree> [--check] [--report <tsv>]

The rule (docs/ORGANIZE.md, "The server's own params"; the owner, 2026-12-15:
"Yes the server only param lines become server_param"): a record's
`param=<name>,<value>` line is cache data, in that world's client cache; every
other param line is `server_param=<name>,<value>`. This rewrites every record
file the revconfigs' lists name, in place, keeping each line's position, value
and comment (only the key changes), and nothing else but one line: a block
left with server params and no `param` line states `param=default` (every
key stated; the client gets no params) before its first server_param:

  (a) a server-only param: a bare name of the world's param name tables
      (pack/<rev>/param.names, and configs/<root>/param.names of a world's
      roots; an `id=name` line is pinned: a client cache holds it);
  (b) a labelled revision's record (osrs<n>) of a type with full order rows
      (loc, npc, obj) that states a Jagex param its row in
      configs/<rev>/all.<type>.order does not list in `249[...]`: Jagex's
      cache does not state it on that record;
  (c) a labelled revision's record of such a type that its cache does not hold
      at all (no id, or an id client.crcs does not name): the server's own
      record, which no client has.

A WORLD's own record (configs/<world>/, server/scripts/<world>/) stating a
Jagex param as `param=` keeps it: the world's client carries it today (the
pure client takes a world record's params as written, less the server-only
ones). A world record that no client file of the world states (a server-only
record of the world) and that states a Jagex param is listed and stops the
run: whether the param is meant for a client cannot be told.

Each file is converted by the revconfig it belongs to (the revision's folders
by the revision, a world's by the world), once. A record that would end up
stating one name both as `param` and as `server_param` stops the run, listed;
nothing is written then. A second run changes nothing. `--check` writes
nothing and exits 1 when a line would change. Counts per type, world and rule.
"""

import argparse
import collections
import configparser
import io
import os
import re
import sys

HEADER = re.compile(r"^\[([^\]]+)\]\s*$")
PARAM = re.compile(r"^param=([^,\s/]+)\s*,")
SERVER_PARAM = re.compile(r"^server_param=([^,\s/]+)\s*,")
LABELLED = re.compile(r"^osrs[0-9]+$")
FULL_ROWS = ("loc", "npc", "obj")
COMMENT = ("//", ";", "#")


def listed(content, world, kind):
    path = os.path.join(content, "pack", world, "%s.packsources" % kind)
    if not os.path.isfile(path):
        return []
    with io.open(path, encoding="utf-8") as f:
        return [s.strip() for s in f if s.strip() and not s.strip().startswith(COMMENT)]


def table(path):
    """{name: id} of `id=name` lines and the set of bare names of a name table."""
    pinned, bare = {}, set()
    if os.path.isfile(path):
        with io.open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                s = line.split("//", 1)[0].strip()
                if not s:
                    continue
                if "=" in s:
                    i, n = s.split("=", 1)
                    if i.strip().isdigit():
                        pinned[n.strip()] = int(i)
                else:
                    bare.add(s)
    return pinned, bare


def revconfig(content, world):
    """(revision, [config roots]) of pack/<world>/pack_revconfig_<world>.ini."""
    c = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    c.read(os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world), encoding="utf-8")
    rev = c.get("sources", "rev", fallback=world)
    roots = c.get("sources", "configs", fallback="").split()
    return rev, roots


def rows(content, rev, kind):
    """{id: set(param ids)} of the revision's full order rows."""
    out = {}
    path = os.path.join(content, "configs", rev, "all.%s.order" % kind)
    if not os.path.isfile(path):
        return out
    with io.open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^(\d+)=(.*)$", line.strip())
            if not m:
                continue
            p = re.search(r"\b249\[([\d,]*)\]", m.group(2))
            out[int(m.group(1))] = set(int(x) for x in p.group(1).split(",") if x) if p else set()
    return out


def held(content, rev):
    """{config group: set of ids} pack/<rev>/client.crcs says the cache holds (ranges expanded lazily)."""
    out = {}
    path = os.path.join(content, "pack", rev, "client.crcs")
    if not os.path.isfile(path):
        return None
    with io.open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^group=(\d+) crc=\w+ ids=(\S*)", line)
            if not m:
                continue
            spans = []
            for part in m.group(2).split(","):
                if "-" in part:
                    a, b = part.split("-")
                    spans.append((int(a), int(b)))
                elif part:
                    spans.append((int(part), int(part)))
            out[int(m.group(1))] = spans
    return out


GROUP_OF = {"loc": 6, "npc": 9, "obj": 10}


def is_held(spans, rid):
    return any(a <= rid <= b for a, b in spans)


class Plan:
    def __init__(self):
        self.changes = {}            # file -> {line index: new line}
        self.counts = collections.Counter()
        self.stop = []


def plan_world(content, world, plan, done):
    rev, roots = revconfig(content, world)
    labelled = bool(LABELLED.match(world))
    pinned, ours = table(os.path.join(content, "pack", rev, "param.names"))
    jagex_ids = dict(table(os.path.join(content, "configs", rev, "all.param.compack"))[0])
    jagex_ids.update(pinned)
    for r in roots:
        if r.startswith("configs/") and r != "configs/%s" % rev:
            p2, b2 = table(os.path.join(content, r, "param.names"))
            ours |= b2
            jagex_ids.update(p2)
    ours -= set(jagex_ids)
    own = ("configs/%s/" % world, "server/scripts/%s/" % world)
    crcs = held(content, rev) if labelled else None
    kinds = sorted(f[:-len(".packsources")] for f in os.listdir(os.path.join(content, "pack", world))
                   if f.endswith(".packsources") and f not in ("script.packsources", "spawn.packsources"))
    for kind in kinds:
        files = [f for f in listed(content, world, kind) if f.startswith(own) and f not in done]
        if not files:
            continue
        ids = table(os.path.join(content, "configs", rev, "all.%s.compack" % kind))[0] if labelled else {}
        order = rows(content, rev, kind) if labelled and kind in FULL_ROWS else {}
        spans = (crcs or {}).get(GROUP_OF.get(kind, -1), []) if labelled and kind in FULL_ROWS else []
        client_names = set()
        if not labelled:
            for f in files:
                if f.startswith("configs/%s/" % world):
                    with io.open(os.path.join(content, f), encoding="utf-8", errors="replace") as h:
                        client_names |= {m.group(1) for m in map(HEADER.match, h) if m}
        stated = collections.defaultdict(lambda: collections.defaultdict(set))   # name -> param -> kinds
        for f in files:
            done.add(f)
            with io.open(os.path.join(content, f), encoding="utf-8", errors="replace", newline="") as h:
                lines = h.read().split("\n")
            name = None
            block = {"param": False, "first_sp": None}

            def close_block():
                # Every key stated: a block left with server params and no
                # `param` line says `param=default` (the client gets none).
                if name is not None and not block["param"] and block["first_sp"] is not None:
                    at = block["first_sp"]
                    cur = plan.changes.get(f, {}).get(at, lines[at])
                    cr = "\r" if cur.endswith("\r") else ""
                    plan.changes.setdefault(f, {})[at] = "param=default" + cr + "\n" + cur
                    plan.counts[(world, kind, "param=default stated")] += 1

            for i, line in enumerate(lines):
                m = HEADER.match(line.rstrip("\r"))
                if m:
                    close_block()
                    name = m.group(1)
                    block = {"param": False, "first_sp": None}
                    continue
                if name is None:
                    continue
                sp = SERVER_PARAM.match(line)
                if sp:
                    stated[name][sp.group(1)].add("server_param")
                    if block["first_sp"] is None:
                        block["first_sp"] = i
                    continue
                if line.startswith("param=") and not PARAM.match(line):
                    block["param"] = True      # the marker, param=default
                    continue
                pm = PARAM.match(line)
                if not pm:
                    continue
                p = pm.group(1)
                why = None
                if p in ours:
                    why = "a: server-only"
                elif labelled and kind in FULL_ROWS:
                    rid = ids.get(name)
                    if rid is None or not is_held(spans, rid):
                        why = "c: no client holds the record"
                    elif jagex_ids.get(p) not in order.get(rid, set()):
                        why = "b: not in the record's 249 row"
                elif not labelled and name not in client_names:
                    plan.stop.append("%s:%d: %s [%s] param %s: a world record no client file of %s states, "
                                     "with a Jagex param: is it meant for a client?" % (f, i + 1, kind, name, p,
                                                                                         world))
                if why:
                    plan.changes.setdefault(f, {})[i] = "server_" + line
                    plan.counts[(world, kind, why)] += 1
                    stated[name][p].add("server_param")
                    if block["first_sp"] is None:
                        block["first_sp"] = i
                else:
                    stated[name][p].add("param")
                    block["param"] = True
            close_block()
        for name, ps in stated.items():
            for p, k in ps.items():
                if len(k) > 1:
                    plan.stop.append("%s [%s] (%s): param %s would be stated both as param and as server_param"
                                     % (kind, name, world, p))


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--report", help="write the counts here (tsv)")
    args = ap.parse_args(argv)
    content = args.content
    worlds = sorted(w for w in os.listdir(os.path.join(content, "pack"))
                    if os.path.isfile(os.path.join(content, "pack", w, "pack_revconfig_%s.ini" % w)))
    # The revisions first: their folders are theirs, whichever world lists them.
    worlds.sort(key=lambda w: (not LABELLED.match(w), w))
    plan = Plan()
    done = set()
    for w in worlds:
        plan_world(content, w, plan, done)
    # A revision's server-field tables (pack/<rev>/<type>.serverfields): every
    # param a table states is a server field the cache does not state on the
    # record it is written to (cachepack unpack adds a table param only where
    # the cache's record has none), so the table states it `server_param`.
    for w in worlds:
        if not LABELLED.match(w):
            continue
        d = os.path.join(content, "pack", w)
        for f in sorted(os.listdir(d)):
            if not f.endswith(".serverfields"):
                continue
            rel = "pack/%s/%s" % (w, f)
            with io.open(os.path.join(content, rel), encoding="utf-8", newline="") as h:
                lines = h.read().split("\n")
            for i, line in enumerate(lines):
                if PARAM.match(line):
                    plan.changes.setdefault(rel, {})[i] = "server_" + line
                    plan.counts[(w, f[:-len(".serverfields")], "serverfields table")] += 1
    for (w, k, why), n in sorted(plan.counts.items()):
        print("server_param_convert: %-14s %-8s %-36s %8d" % (w, k, why, n))
    total = sum(plan.counts.values())
    if args.report:
        with io.open(args.report, "w", encoding="utf-8") as f:
            f.write("world\ttype\trule\tlines\n")
            for (w, k, why), n in sorted(plan.counts.items()):
                f.write("%s\t%s\t%s\t%d\n" % (w, k, why, n))
    if plan.stop:
        for s in plan.stop:
            print("server_param_convert: STOP: %s" % s)
        print("server_param_convert: %d problem(s): nothing written" % len(plan.stop))
        return 1
    if args.check:
        print("server_param_convert: %d change(s) would be made in %d file(s)" % (total, len(plan.changes)))
        return 1 if total else 0
    for f, edits in sorted(plan.changes.items()):
        path = os.path.join(content, f)
        with io.open(path, encoding="utf-8", errors="surrogateescape", newline="") as h:
            lines = h.read().split("\n")
        for i, new in edits.items():
            assert lines[i].startswith(("param=", "server_param=")), (f, i)
            lines[i] = new
        with io.open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as h:
            h.write("\n".join(lines))
    print("server_param_convert: %d change(s) written in %d file(s)" % (total, len(plan.changes)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
