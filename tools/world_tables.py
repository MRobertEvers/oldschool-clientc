#!/usr/bin/env python3
"""One id table per world and type: the steps that finish the move to it (re-runnable).

    python3 tools/world_tables.py plan  --content <tree> [--step S]...
    python3 tools/world_tables.py apply --content <tree> [--step S]...
    python3 tools/world_tables.py ids   --content <tree> --out <dir>

docs/PACK_REVCONFIG.md, "One id table per world and type". LostCity keeps one
`pack/<type>.pack` per type for its world; ours is `pack/<world>/<type>.pack`
beside the world's `<type>.packsources`: every name the world packs, one per
line, `id=name` (the id is fixed: a client cache holds it, or the record was
pinned so) or `name` alone (server-only: the build numbers it
0x01000000 + its rank among the table's bare lines, rscache_nameids.h). A
world's table RESTATES every name it packs, the revision's included; no table
reads another.

Steps, each its own content commit, in this order (`--step` repeats; none =
every step):

  order    configs/<rev>/all.<type>.order -> pack/<rev>/<type>.order. The raw
           config groups (configs/<rev>/config_<n>.bin, .memberpack) stay: they
           are assets in their folder, named by each world's pack line file()
           and [statements], so moving them would break those lines.
  delete   Every table name no record of the world states (the files the type's
           .packsources names) is deleted from the world's table. Bare names
           after a deleted one renumber: `ids --out` before and after lists the
           shift by name.

(The `tables` step, which wrote the tables from the old ones, ran in 2026-12;
the `configs` step, which moved configs/<world>/'s index packs and doc folders,
is gone with the old layout: tools/scripts_move.py moves a world's records and
notes to scripts/<feature>/<world>/, and configs/<world>/ keeps its tables.)

`plan` prints what `apply` would do and writes nothing; `apply` on a tree
already moved does nothing (a second run prints "nothing to do"). A world's
pack files (2_configs.*.pack, 32_server.pack, ...) are hand-kept: no step
regenerates them. A step that moves or removes a file a pack file may name
says so in its notes, and the person running it edits the worlds' lines.
"""

import argparse
import configparser
import os
import re
import shutil
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
import revconfig_lists  # noqa: E402

BAND = 0x01000000
COMMENT = ("//", "#", ";")
PINNED = re.compile(r"^(\d+)=(\S+)$")
INDEX_PACK = re.compile(r"^\d+_[A-Za-z0-9_]+\.pack$")
STEPS = ("order", "delete")
# Server-only name tables that are not config types (pack/<rev>/<ns>.pack).


class Stop(Exception):
    pass


# ---- reading ----------------------------------------------------------------

def table_rows(path):
    """[(id or None, name, line)] of an `id=name` / `name` table ([] if absent)."""
    out = []
    if not os.path.isfile(path):
        return out
    with open(path, encoding="utf-8", errors="replace") as f:
        for n, raw in enumerate(f, 1):
            s = raw.strip()
            if not s or s.startswith(COMMENT):
                continue
            s = s.split()[0]
            m = PINNED.match(s)
            if m:
                out.append((int(m.group(1)), m.group(2), n))
            elif "=" in s:
                raise Stop("%s:%d: a table line is `id=name` or `name`" % (path, n))
            else:
                out.append((None, s, n))
    return out


def ini(path):
    c = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False,
                                  allow_no_value=True, delimiters=("=",))
    c.optionxform = str
    c.read(path)
    return c


def worlds_listed(content):
    c = ini(os.path.join(content, "meta.ini"))
    if c.has_option("worlds", "list"):
        return c.get("worlds", "list").split()
    return None


def worlds_found(content):
    """Once, for a tree whose meta.ini has no list yet: every pack/<w>/ holding
    pack_revconfig_<w>.ini, revisions first, then by name."""
    pack = os.path.join(content, "pack")
    found = sorted(w for w in os.listdir(pack)
                   if os.path.isfile(os.path.join(pack, w, "pack_revconfig_%s.ini" % w)))
    return sorted(found, key=lambda w: (layout(content, w)["rev"] != w, w))


def layout(content, world):
    c = ini(os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world))
    src = c["sources"] if c.has_section("sources") else {}
    rev = (src.get("rev") or "").strip() or world
    roots = (src.get("configs") or "").split()
    own = [r for r in roots if r.startswith("configs/") and r != "configs/%s" % rev]
    return {"rev": rev, "roots": roots, "own": own[-1] if own else None}


# ---- today's numbering (what the build reads before the move) ---------------


def new_ids(rows):
    """{name: id} of a new table's rows [(id or None, name)] by the one rule."""
    out, rank = {}, 0
    for ident, name in rows:
        if ident is None:
            out[name] = BAND + rank
            rank += 1
        else:
            out[name] = ident
    return out


def records(content, world, ty):
    lst = os.path.join(content, "pack", world, "%s.packsources" % ty)
    if not os.path.isfile(lst):
        return None
    names = set()
    for p in revconfig_lists.read_packsources(lst, ("." + ty,)):
        with open(os.path.join(content, p), encoding="utf-8", errors="replace") as f:
            for raw in f:
                m = re.match(r"^\[([^\]]+)\]", raw)
                if m:
                    names.add(m.group(1))
    return names


# ---- the steps ----------------------------------------------------------------

class Plan:
    def __init__(self, content):
        self.content = content
        self.writes = {}      # rel path -> text
        self.moves = []       # (from rel, to rel)
        self.removes = []     # rel paths (files or folders)
        self.notes = []

    def rel(self, path):
        return os.path.relpath(path, self.content).replace(os.sep, "/")

    def write(self, path, text):
        rel = self.rel(path)
        full = os.path.join(self.content, rel)
        if os.path.isfile(full):
            with open(full, encoding="utf-8", errors="replace", newline="") as f:
                if f.read() == text:
                    return
        self.writes[rel] = text

    def move(self, src, dst):
        if os.path.exists(os.path.join(self.content, src)):
            self.moves.append((src, dst))

    def remove(self, rel):
        if os.path.exists(os.path.join(self.content, rel)) and rel not in self.removes:
            self.removes.append(rel)

    def empty(self):
        return not (self.writes or self.moves or self.removes)

    def show(self):
        for rel in sorted(self.writes):
            print("write  %s (%d lines)" % (rel, self.writes[rel].count("\n")))
        for a, b in self.moves:
            print("move   %s -> %s" % (a, b))
        for rel in sorted(self.removes):
            print("remove %s" % rel)
        for n in self.notes:
            print("note   %s" % n)

    def apply(self):
        for rel, text in sorted(self.writes.items()):
            full = os.path.join(self.content, rel)
            os.makedirs(os.path.dirname(full), exist_ok=True)
            with open(full, "w", encoding="utf-8", newline="\n") as f:
                f.write(text)
        for a, b in self.moves:
            dst = os.path.join(self.content, b)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            if os.path.exists(dst):
                raise Stop("%s: exists; a move does not overwrite" % b)
            os.rename(os.path.join(self.content, a), dst)
        for rel in sorted(self.removes, reverse=True):
            full = os.path.join(self.content, rel)
            if os.path.isdir(full):
                shutil.rmtree(full)
            elif os.path.exists(full):
                os.remove(full)


def step_order(plan, worlds):
    content = plan.content
    for rev in sorted({layout(content, w)["rev"] for w in worlds}):
        cfg = os.path.join(content, "configs", rev)
        if not os.path.isdir(cfg):
            continue
        for f in sorted(os.listdir(cfg)):
            m = re.match(r"^all\.([a-z]+)\.order$", f)
            if m:
                plan.move("configs/%s/%s" % (rev, f), "pack/%s/%s.order" % (rev, m.group(1)))


def step_delete(plan, worlds):
    content = plan.content
    for world in worlds:
        pdir = os.path.join(content, "pack", world)
        # world.ini [names] tables are server-only name tables (osrs1's stat and
        # hitsplat): their names are constants, not records, so none is deleted.
        wini = ini(os.path.join(pdir, "world.ini"))
        name_tables = set(wini["names"]) if wini.has_section("names") else set()
        for ty in sorted(f[:-5] for f in os.listdir(pdir)
                         if f.endswith(".pack") and not INDEX_PACK.match(f)):
            if ty in name_tables:
                continue
            recs = records(content, world, ty)
            if recs is None:
                continue
            path = os.path.join(pdir, ty + ".pack")
            rows = table_rows(path)
            gone = [nm for _, nm, _ in rows if nm not in recs]
            if not gone:
                continue
            gone_set = set(gone)
            with open(path, encoding="utf-8") as f:
                kept = [l for l in f if not (l.strip() and not l.strip().startswith(COMMENT)
                                             and l.strip().split()[0].split("=")[-1] in gone_set)]
            plan.write(path, "".join(kept))
            plan.notes.append("%s %s: %d name(s) with no record deleted" % (world, ty, len(gone)))


def ids_dump(content, out):
    """<out>/<world>.<type>.ids: `name id` of every table, sorted by name: the
    before/after of a step, diffed by name."""
    os.makedirs(out, exist_ok=True)
    for world in worlds_listed(content) or worlds_found(content):
        pdir = os.path.join(content, "pack", world)
        for f in sorted(os.listdir(pdir)):
            if f.endswith(".pack") and not INDEX_PACK.match(f) and os.path.isfile(os.path.join(pdir, f)):
                rows = table_rows(os.path.join(pdir, f))
                ids = new_ids([(i, nm) for i, nm, _ in rows])
                with open(os.path.join(out, "%s.%s.ids" % (world, f[:-5])), "w") as g:
                    g.writelines("%s %d\n" % (nm, ids[nm]) for nm in sorted(ids))


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("mode", choices=("plan", "apply", "ids"))
    ap.add_argument("--content", required=True)
    ap.add_argument("--step", action="append", choices=STEPS)
    ap.add_argument("--out")
    a = ap.parse_args(argv)
    content = os.path.abspath(a.content)
    try:
        if a.mode == "ids":
            ids_dump(content, a.out)
            return 0
        steps = a.step or list(STEPS)
        plan = Plan(content)
        worlds = worlds_listed(content) or worlds_found(content)
        if a.mode == "apply" and plan.writes:
            plan.apply()
            plan = Plan(content)
        for s in STEPS:
            if s in steps:
                {"order": step_order, "delete": step_delete}[s](plan, worlds)
        if plan.empty():
            print("world_tables: nothing to do")
            return 0
        plan.show()
        if a.mode == "apply":
            plan.apply()
            print("world_tables: applied")
    except Stop as e:
        print("world_tables: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
