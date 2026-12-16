#!/usr/bin/env python3
"""One id table per world and type: move a content tree to it (re-runnable).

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

  tables   For every world of meta.ini's `[worlds] list` (written first from
           the folders under pack/ that hold a pack revconfig, when the list is
           absent): pack/<world>/<type>.pack from what the world's build reads
           today, in the order the build numbers it: the revision's member index
           (configs/<rev>/all.<type>.compack), the revision's own table
           (pack/<rev>/<type>.names), then the world's own
           (configs/<world>/<type>.names, which restates every earlier world's);
           the server-only name tables (stat.pack, category.pack; osrs1's
           server/scripts/osrs1/_tables/) restated per world. Every id is
           checked against today's numbering (0 differences, or it stops).
           Then the old tables go: configs/<rev>/all.<type>.compack,
           pack/<rev>/<type>.names, pack/<world>/tables/, configs/<world>/<type>.names,
           configs/<world>/stat.pack. Nothing is dropped here: every name keeps
           its id (the `delete` step takes out the names no record states).
  order    configs/<rev>/all.<type>.order -> pack/<rev>/<type>.order. The raw
           config groups (configs/<rev>/config_<n>.bin, .memberpack) stay: they
           are assets in their folder, named by each world's pack line file()
           and [statements], so moving them would break those lines.
  configs  Every configs/*/.revision marker removed (a world's revision is its
           pack revconfig's `[sources] rev`), and a revision's configs/<rev>/
           the order step emptied.
  delete   Every table name no record of the world states (the files the type's
           .packsources names) is deleted from the world's table. Bare names
           after a deleted one renumber: `ids --out` before and after lists the
           shift by name.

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
TYPE_LINE = re.compile(r"^\s*(\d+)\s*=\s*(\w+)\s*@\s*(.*)$")
EXCEPT = re.compile(r'except\("([^"]+)"\)')
STEPS = ("tables", "order", "configs", "delete")
# Server-only name tables that are not config types (pack/<rev>/<ns>.pack).
NAME_PACKS = ("stat", "category")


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


def body_comments(path):
    """The comment lines of a table after its first blank line (its header is
    the first comment block): a section a person wrote, kept with the lines
    that follow it."""
    if not os.path.isfile(path):
        return {}
    out, pending, header = {}, [], True
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            s = raw.rstrip("\n")
            if header:
                if s.strip().startswith(COMMENT):
                    continue
                header = False
            if not s.strip():
                continue
            if s.strip().startswith(COMMENT):
                pending.append(s.strip())
                continue
            name = s.strip().split()[0].split("=")[-1]
            if pending:
                out[name] = pending
                pending = []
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


def server_lines(content, world):
    """{type: (gid, [table paths from the content root], excepts)} of the
    world's 2_configs.server.pack (the server's line names every table)."""
    out = {}
    pdir = os.path.join(content, "pack", world)
    path = os.path.join(pdir, "2_configs.server.pack")
    if not os.path.isfile(path):
        return out
    with open(path, encoding="utf-8") as f:
        for raw in f:
            m = TYPE_LINE.match(raw)
            if not m:
                continue
            gid, ty, rest = m.groups()
            excepts = set(EXCEPT.findall(rest))
            words = EXCEPT.sub("", rest).split()
            out[ty] = (int(gid), [os.path.relpath(os.path.normpath(os.path.join(pdir, w)), content)
                                  .replace(os.sep, "/") for w in words], excepts)
    return out


# ---- today's numbering (what the build reads before the move) ---------------

def old_rows(content, world, ty):
    """[(id, name, pinned)] of the world's type as today's build numbers it:
    the cache's member index pins, then our names (the revision's table, then
    the world's own last root's), bare names 0x01000000 + first-appearance
    rank (rscache_nameids.c). Excepted names are the world's own (same id)."""
    lay = layout(content, world)
    rev = lay["rev"]
    sources = [os.path.join(content, "configs", rev, "all.%s.compack" % ty),
               os.path.join(content, "pack", rev, "%s.names" % ty)]
    if lay["own"]:
        sources.append(os.path.join(content, lay["own"], "%s.names" % ty))
    order, pins, where = [], {}, {}
    for path in sources:
        for ident, name, n in table_rows(path):
            if name not in pins:
                pins[name] = None
                order.append(name)
                where[name] = (path, n)
            if ident is not None:
                if pins[name] is not None and pins[name] != ident:
                    raise Stop("%s:%d: `%s` is pinned at %d and at %d" % (path, n, name, pins[name], ident))
                pins[name] = ident
    out, rank = [], 0
    for name in order:
        if pins[name] is not None:
            out.append((pins[name], name, True))
        else:
            out.append((BAND + rank, name, False))
            rank += 1
    return out, where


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


def config_types(content, world):
    lay = layout(content, world)
    types = set(server_lines(content, world))
    rev_pack = os.path.join(content, "pack", lay["rev"])
    for f in os.listdir(rev_pack):
        if f.endswith(".names"):
            types.add(f[:-6])
    rev_cfg = os.path.join(content, "configs", lay["rev"])
    if os.path.isdir(rev_cfg):
        for f in os.listdir(rev_cfg):
            if f.startswith("all.") and f.endswith(".compack"):
                types.add(f[4:-8])
    if lay["own"] and os.path.isdir(os.path.join(content, lay["own"])):
        for f in os.listdir(os.path.join(content, lay["own"])):
            if f.endswith(".names"):
                types.add(f[:-6])
    return sorted(types)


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


HEADER = (
    "// The {world} world's {ty} ids (docs/PACK_REVCONFIG.md, \"One id table per world\n"
    "// and type\"): every {ty} the world packs, its records in the files\n"
    "// {ty}.packsources names. `id=name`: the id is fixed (a client cache holds it).\n"
    "// `name` alone: server-only, numbered by the build from 0x01000000 in line\n"
    "// order, so a new one goes at the end. A name no record states, or a record\n"
    "// this table does not name, fails the pack. Restates every name the world packs.\n")


def write_table(path, world, ty, rows, comments):
    text = HEADER.format(world=world, ty=ty) + "\n"
    for ident, name in rows:
        for c in comments.get(name, []):
            text += c + "\n"
        text += ("%d=%s\n" % (ident, name)) if ident is not None else (name + "\n")
    return path, text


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


def ensure_worlds(plan):
    listed = worlds_listed(plan.content)
    if listed is not None:
        return listed
    found = worlds_found(plan.content)
    path = os.path.join(plan.content, "meta.ini")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    text = text.rstrip("\n") + (
        "\n\n[worlds]\n"
        "; Every world of this tree (pack/<world>/): its id tables, its lists and its\n"
        "; layout. The editor's id allocator and tools/check_world_files.py read this\n"
        "; list; nothing walks pack/ for worlds.\n"
        "list = %s\n" % " ".join(found))
    plan.write(path, text)
    return found


def name_pack_rows(content, world):
    """{ns: [(id, name)]} the world's server-only name tables restate."""
    lay = layout(content, world)
    rev = lay["rev"]
    out = {}
    if rev == world:
        wini = ini(os.path.join(content, "pack", world, "world.ini"))
        for ns, path in (wini["names"].items() if wini.has_section("names") else []):
            out[ns] = [(i, nm) for i, nm, _ in table_rows(os.path.join(content, path))]
        for ns in NAME_PACKS:
            path = os.path.join(content, "pack", rev, ns + ".pack")
            if ns not in out and os.path.isfile(path):
                out[ns] = [(i, nm) for i, nm, _ in table_rows(path)]
        return out
    for ns in NAME_PACKS:
        rows = [(i, nm) for i, nm, _ in table_rows(os.path.join(content, "pack", rev, ns + ".pack"))]
        # Each world root after the revision's adds its own lines (the extras
        # world's `24=summoning`), in the order the generator listed them.
        for r in lay["roots"]:
            if r.startswith("configs/") and r != "configs/%s" % rev:
                have = {nm for _, nm in rows}
                rows += [(i, nm) for i, nm, _ in table_rows(os.path.join(content, r, ns + ".pack"))
                         if nm not in have]
        if rows:
            out[ns] = rows
    return out


def old_tables(content, worlds):
    """The files today's tables are spread over (empty once moved)."""
    out = []
    for world in worlds:
        lay = layout(content, world)
        rev_cfg = os.path.join(content, "configs", lay["rev"])
        if os.path.isdir(rev_cfg):
            out += ["configs/%s/%s" % (lay["rev"], f) for f in os.listdir(rev_cfg) if f.endswith(".compack")]
        pdir = os.path.join(content, "pack", world)
        out += ["pack/%s/%s" % (world, f) for f in os.listdir(pdir) if f.endswith(".names")]
        if os.path.isdir(os.path.join(pdir, "tables")):
            out.append("pack/%s/tables" % world)
        own = os.path.join(content, lay["own"]) if lay["own"] else None
        if own and os.path.isdir(own):
            out += ["%s/%s" % (lay["own"], f) for f in os.listdir(own)
                    if f.endswith(".names") or f in [ns + ".pack" for ns in NAME_PACKS]]
    return sorted(set(out))


def step_tables(plan, worlds):
    content = plan.content
    if not old_tables(content, worlds):
        return
    for world in worlds:
        lay = layout(content, world)
        pdir = os.path.join(content, "pack", world)
        moved = 0
        for ty in config_types(content, world):
            rows, where = old_rows(content, world, ty)
            lines = [(i if p else None, nm) for i, nm, p in rows]
            ids_old = {nm: i for i, nm, _ in rows}
            ids_new = new_ids(lines)
            diff = [nm for nm in ids_new if ids_new[nm] != ids_old[nm]]
            if diff:
                raise Stop("%s %s: %d id(s) would move: %s" % (world, ty, len(diff), " ".join(diff[:8])))
            comments = {}
            for path, _ in [(os.path.join(content, "pack", lay["rev"], "%s.names" % ty), 0)] + (
                    [(os.path.join(content, lay["own"], "%s.names" % ty), 0)] if lay["own"] else []):
                comments.update(body_comments(path))
            if lines:
                plan.write(*write_table(os.path.join(pdir, "%s.pack" % ty), world, ty, lines, comments))
                moved += 1
        for ns, rows in sorted(name_pack_rows(content, world).items()):
            target = os.path.join(pdir, ns + ".pack")
            src = os.path.join(content, "pack", lay["rev"], ns + ".pack")
            if world == lay["rev"] and os.path.isfile(target):
                continue   # the revision's own file, already its table
            text = ("// The %s world's %s names (docs/PACK_REVCONFIG.md, \"One id table per world\n"
                    "// and type\"): `id=name`, every name the world's server packs.\n\n" % (world, ns)
                    + "".join("%d=%s\n" % (i, nm) for i, nm in rows))
            plan.write(target, text)
        plan.notes.append("%s: %d id tables" % (world, moved))
    # The old tables.
    for rel in old_tables(content, worlds):
        plan.remove(rel)
    plan.notes.append("the worlds' pack files are hand-kept: edit any line that named a "
                      "removed table")
    for world in worlds:
        lay = layout(content, world)
        pdir = os.path.join(content, "pack", world)
        if lay["rev"] == world:
            wini = ini(os.path.join(pdir, "world.ini"))
            if wini.has_section("names"):
                text = open(os.path.join(pdir, "world.ini"), encoding="utf-8").read()
                for ns, path in wini["names"].items():
                    if path != "pack/%s/%s.pack" % (world, ns):
                        plan.remove(path)
                        text = re.sub(r"(?m)^(%s\s*=\s*)%s\s*$" % (re.escape(ns), re.escape(path)),
                                      r"\g<1>pack/%s/%s.pack" % (world, ns), text)
                plan.write(os.path.join(pdir, "world.ini"), text)
                d = os.path.join(content, "server", "scripts", world, "_tables")
                if os.path.isdir(d):
                    plan.remove(plan.rel(d))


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


def step_configs(plan, worlds):
    content = plan.content
    for world in worlds:
        plan.remove("configs/%s/.revision" % world)
    for rev in sorted({layout(content, w)["rev"] for w in worlds}):
        cfg = os.path.join(content, "configs", rev)
        plan.remove("configs/%s/.revision" % rev)
        if os.path.isdir(cfg):
            left = [f for f in os.listdir(cfg) if f != ".revision" and not any(
                (a == "configs/%s/%s" % (rev, f)) for a, _ in plan.moves)]
            if not left:
                plan.remove("configs/%s" % rev)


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
        worlds = ensure_worlds(plan)
        if a.mode == "apply" and plan.writes:
            plan.apply()
            plan = Plan(content)
        for s in STEPS:
            if s in steps:
                {"tables": step_tables, "order": step_order, "configs": step_configs,
                 "delete": step_delete}[s](plan, worlds)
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
