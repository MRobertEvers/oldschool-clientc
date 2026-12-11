#!/usr/bin/env python3
"""Make `configs/all.<type>` the pure unpack of a revision's cache again, and
move everything the tree states differently into `configs/treeedits.<type>`.

    python3 tools/pack_pure_split.py --content <tree> --cache <cache dir>
        [--rev osrs243] [--types npc,loc,...] [--cachepack PATH] [--work DIR]
        [--check | --apply [--no-verify]]

docs/PACK_REVCONFIG.md, "A labelled revision matches its cache exactly": the
client half of a pack revconfig named for a Jagex revision is that revision's
cache. With `[sources] client = pure` (tools/pack_revconfig_init.py --pure)
the packers encode a client record from `configs/all.<type>` ALONE, so that
file must say what the cache says and nothing else. What the tree authored in
it -- a loc's category, an npc's desc, a renamed op, a dropped param, a server
param stated on every obj, a record only the tree has -- is the server's, and
this tool moves it, mechanically and reproducibly, so the files say so:

  configs/all.<type>        rewritten from `cachepack unpack` of the cache, in
                            the tree's own names and with its field registers
                            (the unpack runs in a scratch copy of the tree's
                            meta.ini, *.ini, fields/, pack/*.pack and
                            configs/*.compack).
  configs/treeedits.<type>  generated: for every record whose block differed,
                            the lines that restore the tree's value; for every
                            record the cache does not hold, its whole block.
                            It merges at rank 1 (cachepack cp_merge_rank_for),
                            directly above the export and below every
                            `*.generated.*` and authored layer, so the merged
                            record every server reader sees is what it was.

How a difference is written, by the merge's rules (cp_merge.c):
  a scalar key           `key=<tree value>` replaces the export's line.
  a param                `param=<name>,<value>` replaces that entry; when the
                         tree dropped a param the cache states, `param=default`
                         first (clears the export's map), then every param the
                         tree states.
  a list (a key the      `key=default` then the tree's lines, or the tree's
  export repeats)        marker alone; the tree-edits rank drops its own marker
                         when an entry follows (cp_merge.c).
  a dbrow column         every `data=<column>,...` line the tree states for it
                         (a column stated replaces the export's tuples).

--check prints what would move, per type, and exits 1 when anything would
(0 when the tree is already pure). --apply writes the files; unless
--no-verify, it first packs the server half (`cachepack pack --server-only`)
of the tree as it is, then after the split, and compares every group of the
two server packs: any difference is reported and the tree is put back as it
was, exit 1.

A type cachepack has no encoder for, or whose all.<type> the tree does not
have, is left alone. The tool never edits anything but configs/all.<type> and
configs/treeedits.<type>.
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DEFAULT_CACHEPACK = os.path.join(REPO, "3rd", "rscache", "tools", "cachepack", "cachepack")
MARKERS = ("default", "empty")
EDITS = "treeedits"
# rscache_serverpack.h: the server pack's group of per-type client-id lists.
CLIENT_IDS_GROUP = 193


# ---- text ------------------------------------------------------------------

def read_text(path):
    with open(path, "r", encoding="latin-1") as f:
        return f.read()


def parse_blocks(text):
    """(header lines, [(name, [(key, value)])]) of a config file, in order.
    `//` comment lines inside blocks are dropped (the unpack writes none)."""
    header = []
    blocks = []
    cur = None
    for raw in text.split("\n"):
        line = raw.rstrip("\r")
        s = line.strip()
        if s.startswith("[") and s.endswith("]") and len(s) > 2:
            cur = (s[1:-1], [])
            blocks.append(cur)
            continue
        if cur is None:
            header.append(line)
            continue
        if not s or s.startswith("//"):
            continue
        key, sep, value = line.partition("=")
        if not sep:
            raise ValueError("block [%s]: a line with no `=`: %r" % (cur[0], line))
        cur[1].append((key.strip(), value))
    return header, blocks


def write_blocks(blocks):
    out = []
    for name, lines in blocks:
        out.append("[%s]" % name)
        out.extend("%s=%s" % kv for kv in lines)
        out.append("")
    return "\n".join(out)


def is_marker(value):
    return value.strip() in MARKERS


def subkey(value):
    return value.split(",", 1)[0].strip()


# ---- the difference of one block -------------------------------------------

def fields_of(lines, multi):
    """{field: [values]} in first-statement order. A field is the key; a param
    entry is ("param", name); a dbrow column is ("data", column)."""
    out = {}
    for key, value in lines:
        if key == "param" and not is_marker(value):
            f = ("param", subkey(value))
        elif key == "data" and not is_marker(value):
            f = ("data", subkey(value))
        else:
            f = (key,)
        out.setdefault(f, []).append(value)
    return out


def block_edits(tree, pure, multi):
    """The lines that, merged at the tree-edits rank over `pure`, give `tree`.
    None when there is nothing to say; raises ValueError for a difference the
    merge cannot express."""
    if tree == pure:
        return None
    t = fields_of(tree, multi)
    p = fields_of(pure, multi)
    out = []

    # params: one map
    t_params = [(k, v) for k, v in tree if k == "param"]
    p_params = [(k, v) for k, v in pure if k == "param"]
    if t_params != p_params:
        t_names = {subkey(v) for _, v in t_params if not is_marker(v)}
        p_names = {subkey(v) for _, v in p_params if not is_marker(v)}
        if p_names - t_names:
            # The tree dropped an entry: clear the export's map, state the tree's.
            out.append(("param", "default"))
            out.extend((k, v) for k, v in t_params if not is_marker(v))
        else:
            for f, values in t.items():
                if f[0] == "param" and len(f) == 2 and values != p.get(f):
                    out.extend(("param", v) for v in values)

    for f, values in t.items():
        if f[0] == "param":
            continue
        old = p.get(f)
        if values == old:
            continue
        key = f[0]
        if key == "data":
            out.extend((key, v) for v in values)
            continue
        listy = key in multi or len(values) > 1 or (old is not None and len(old) > 1)
        if not listy:
            out.append((key, values[0]))
            continue
        if all(is_marker(v) for v in values):
            out.extend((key, v) for v in values)
        elif old is None or all(is_marker(v) for v in old):
            out.extend((key, v) for v in values)
        else:
            out.append((key, "default"))
            out.extend((key, v) for v in values)

    for f, values in p.items():
        if f in t or f[0] == "param":
            continue
        if f[0] == "data":
            raise ValueError("dbrow column %s the cache states is gone from the tree" % f[1])
        # Every block states every key; a key the tree leaves out entirely is
        # one the export states and the tree's packer never saw.
        raise ValueError("key %s the cache states is not in the tree's block" % f[0])
    return out


def field_ids(lines):
    """The fields a block of edits lines states; a param marker is the whole map."""
    out = set()
    for key, value in lines:
        if key in ("param", "data") and not is_marker(value):
            out.add((key, subkey(value)))
        elif key == "param":
            out.add(("param", "*"))
        else:
            out.add((key,))
    return out


def line_field(key, value):
    if key in ("param", "data") and not is_marker(value):
        return (key, subkey(value))
    if key == "param":
        return ("param", "*")
    return (key,)


def fold_edits(old_blocks, new_blocks):
    """(edits blocks, shadowed lines): what all.<type> states beyond the cache
    now (`new`, rank 0 in the tree as committed) under the edits file's lines
    (`old`, rank 1): the merge every packer runs over the two files today, so
    the server's view does not move. A line of `new` a field of `old` hides is
    counted: it was already hidden."""
    old_by = {n: l for n, l in old_blocks}
    out = []
    shadowed = 0
    for name, lines in new_blocks:
        older = old_by.pop(name, None)
        if older is None:
            out.append((name, lines))
            continue
        ids = field_ids(older)
        kept = []
        for key, value in lines:
            if (key == "param" and ("param", "*") in ids) or line_field(key, value) in ids:
                if (key, value) not in older:
                    shadowed += 1
                continue
            kept.append((key, value))
        out.append((name, kept + older))
    out.extend((n, l) for n, l in old_blocks if n in old_by)
    return out, shadowed


def multi_keys(blocks):
    """Keys the export states more than once in one block: lists (cp_merge.c
    learn_arity)."""
    multi = set()
    for _, lines in blocks:
        seen = set()
        for key, _ in lines:
            if key in seen:
                multi.add(key)
            seen.add(key)
    return multi


def split_type(tree_text, pure_text):
    """(new all.<type> text, edits blocks, stats) of one type."""
    _, tree_blocks = parse_blocks(tree_text)
    pure_header, pure_blocks = parse_blocks(pure_text)
    pure_by = {n: l for n, l in pure_blocks}
    multi = multi_keys(pure_blocks)
    edits = []
    stats = {"records": len(tree_blocks), "changed": 0, "lines": 0, "tree_only": 0,
             "cache_only": 0, "unexpressible": []}
    seen = set()
    for name, lines in tree_blocks:
        if name in seen:
            raise ValueError("[%s] twice in all.<type>" % name)
        seen.add(name)
        pure = pure_by.get(name)
        if pure is None:
            edits.append((name, lines))
            stats["tree_only"] += 1
            stats["lines"] += len(lines)
            continue
        try:
            diff = block_edits(lines, pure, multi)
        except ValueError as e:
            stats["unexpressible"].append("[%s] %s" % (name, e))
            continue
        if diff:
            edits.append((name, diff))
            stats["changed"] += 1
            stats["lines"] += len(diff)
    stats["cache_only"] = sum(1 for n, _ in pure_blocks if n not in seen)
    return pure_text, edits, stats


# ---- the pure unpack ---------------------------------------------------------

def scratch_tree(content, work):
    """A copy of what the unpack reads to spell records the tree's way."""
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(os.path.join(work, "configs"))
    for name in os.listdir(content):
        src = os.path.join(content, name)
        if os.path.isfile(src) and name.endswith(".ini"):
            shutil.copy2(src, os.path.join(work, name))
    if os.path.isdir(os.path.join(content, "fields")):
        shutil.copytree(os.path.join(content, "fields"), os.path.join(work, "fields"))
    os.makedirs(os.path.join(work, "pack"))
    for name in os.listdir(os.path.join(content, "pack")):
        src = os.path.join(content, "pack", name)
        if os.path.isfile(src) and name.endswith(".pack"):
            shutil.copy2(src, os.path.join(work, "pack", name))
    for name in os.listdir(os.path.join(content, "configs")):
        if name.endswith(".compack"):
            shutil.copy2(os.path.join(content, "configs", name),
                         os.path.join(work, "configs", name))


def read_compack(path):
    """{name: id} and {id: name} of an `id=name` member index."""
    by_name, by_id = {}, {}
    for raw in read_text(path).split("\n"):
        line = raw.split("//", 1)[0].strip()
        if "=" not in line:
            continue
        key, _, value = line.partition("=")
        key, value = key.strip(), value.strip()
        if key.isdigit() and value:
            by_name.setdefault(value, int(key))
            by_id[int(key)] = value
    return by_name, by_id



def component_respeller(content, unpack):
    """A function over one config line's value: each `<interface>:<child>` the
    unpack spelled with the cache's own component name, respelled with the
    tree's name for that child wherever the tree's encoder would otherwise read
    it as another child (`interfaces/<name>.compack` renamed it, or the cache's
    name is a number the encoder takes for a child index). None when the trees
    agree everywhere."""
    import re
    ours = os.path.join(unpack, "interfaces")
    theirs = os.path.join(content, "interfaces")
    if not (os.path.isdir(ours) and os.path.isdir(theirs)):
        return None
    fixes = {}
    for f in os.listdir(ours):
        if not f.endswith(".compack"):
            continue
        tree_path = os.path.join(theirs, f)
        if not os.path.isfile(tree_path):
            continue
        iface = f[:-len(".compack")]
        cache_names, _ = read_compack(os.path.join(ours, f))
        tree_names, tree_ids = read_compack(tree_path)
        for name, child in cache_names.items():
            reads = tree_names.get(name, int(name) if name.isdigit() else None)
            if reads != child and child in tree_ids:
                fixes["%s:%s" % (iface, name)] = "%s:%s" % (iface, tree_ids[child])
    if not fixes:
        return None
    token = re.compile(r"[A-Za-z0-9_]+:[A-Za-z0-9_.+-]+")

    def respell(value):
        return token.sub(lambda m: fixes.get(m.group(0), m.group(0)), value)
    respell.count = len(fixes)
    return respell


def respell_text(text, respell):
    out = []
    changed = 0
    for line in text.split("\n"):
        key, sep, value = line.partition("=")
        if sep and ":" in value and not line.startswith("["):
            new = respell(value)
            if new != value:
                changed += 1
                line = key + "=" + new
        out.append(line)
    return "\n".join(out), changed


def pure_unpack(cachepack, cache, rev, content, work, types, assets):
    scratch_tree(content, work)
    cmd = [cachepack, "unpack", "--cache", cache, "--rev", rev, "--src", work]
    if types:
        cmd += ["--types", ",".join(types)]
    if assets:
        cmd += ["--assets"]
    run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         universal_newlines=True)
    if run.returncode != 0:
        sys.stderr.write(run.stdout)
        raise SystemExit("pack_pure_split: cachepack unpack failed (%d)" % run.returncode)
    renamed = []
    for name in sorted(os.listdir(os.path.join(work, "configs"))):
        if not name.endswith(".compack"):
            continue
        mine = os.path.join(content, "configs", name)
        if os.path.isfile(mine) and read_text(mine) != read_text(
                os.path.join(work, "configs", name)):
            renamed.append(name)
    return renamed


# ---- assets --------------------------------------------------------------------

def index_packs(pack_dir):
    """{index: [(group id, name)]} of the tree's `pack/<n>_<kind>.pack` files,
    config groups (2) aside."""
    out = {}
    for f in sorted(os.listdir(pack_dir)):
        head, _, tail = f.partition("_")
        if not head.isdigit() or not f.endswith(".pack") or int(head) == 2:
            continue
        rows = []
        for raw in read_text(os.path.join(pack_dir, f)).split("\n"):
            line = raw.strip()
            if not line or line.startswith("//") or line.startswith("#") or "=" not in line:
                continue
            key, _, value = line.partition("=")
            if key.strip().isdigit() and value.split():
                rows.append((int(key.strip()), value.split()[0]))
        out[int(head)] = rows
    return out


def stems(root, dirs):
    """{(top dir, name): {ext: path}} for every file under `root/<dir>`; a
    name keeps its subfolders (`npc/goblin`)."""
    out = {}
    for d in dirs:
        base = os.path.join(root, d)
        for dirpath, _, names in os.walk(base):
            for n in names:
                rel = os.path.relpath(os.path.join(dirpath, n), base).replace(os.sep, "/")
                stem, dot, ext = rel.rpartition(".")
                if not dot:
                    continue
                out.setdefault((d, stem), {})[ext] = os.path.join(dirpath, n)
    return out


def same_files(a, b):
    if set(a) != set(b):
        return False
    for ext in a:
        with open(a[ext], "rb") as x, open(b[ext], "rb") as y:
            if x.read() != y.read():
                return False
    return True


def built_differs(built, cache):
    """{index: set(group)} of the asset groups a built client cache holds
    differently from the revision's (tools/pack_client_records_compare.py's
    rule: decompressed bytes, a sprite by its pixels)."""
    sys.path.insert(0, HERE)
    import pack_client_records_compare as cmp
    b, j = cmp.Cache(built), cmp.Cache(cache)
    out = {}
    for index in sorted(set(b.tables) & set(j.tables)):
        if index in (2, 24):
            continue
        for g in sorted(set(b.tables[index]) & set(j.tables[index])):
            if cmp.split(b.stored(index, g))[0] == cmp.split(j.stored(index, g))[0]:
                continue
            try:
                bf, jf = b.files(index, g), j.files(index, g)
            except Exception:
                out.setdefault(index, set()).add(g)
                continue
            if set(bf) != set(jf) or any(not cmp.same_asset(index, bf[f], jf[f]) for f in bf):
                out.setdefault(index, set()).add(g)
    return out


def split_assets(content, unpack, rev, apply, wrong=None):
    """The asset groups whose tree files differ from the cache's unpack.

    The tree's file stays (a tree-client build, the live world, reads it); the
    cache's version is written beside it in the pool, `<kind>/<rev>/<name>`,
    and `pack/<rev>_pure_assets.txt` says which group the pure client takes
    from there (tools/pack_revconfig_init.py --pure). Returns [(index, group,
    name, kind dir)]."""
    packs = index_packs(os.path.join(content, "pack"))
    # A group an earlier run redirected stays redirected while the tree's file
    # still differs from the cache's: a client built from the pure layout packs
    # it right, which is the redirect working, not the redirect being unneeded.
    out_path = os.path.join(content, "pack", rev, "pure_assets.txt")
    stale = os.path.join(content, "pack", "%s_pure_assets.txt" % rev)  # the first split's
    earlier = set()
    for earlier_path in (out_path, stale):
        if not os.path.isfile(earlier_path):
            continue
        for raw in read_text(earlier_path).split("\n"):
            parts = raw.split()
            if len(parts) == 4 and parts[0].isdigit() and parts[1].isdigit():
                earlier.add((int(parts[0]), int(parts[1])))
    tops = [d for d in sorted(os.listdir(unpack))
            if os.path.isdir(os.path.join(unpack, d)) and d not in ("configs", "pack")]
    cache_stems = stems(unpack, tops)
    by_name = {}
    for (d, stem) in cache_stems:
        by_name.setdefault(stem, set()).add(d)
    moved = []
    tree_stems_cache = {}
    for index, rows in sorted(packs.items()):
        # The kind's folder: where the unpack put this index's names.
        votes = {}
        for _, name in rows[:50]:
            for d in by_name.get(name, ()):
                votes[d] = votes.get(d, 0) + 1
        if not votes:
            continue
        d = max(votes, key=votes.get)
        if d not in tree_stems_cache:
            tree_stems_cache[d] = stems(content, [d])
        tree = tree_stems_cache[d]
        for gid, name in rows:
            if wrong is not None and gid not in wrong.get(index, ()) and \
                    (index, gid) not in earlier:
                continue  # the client packs it as the cache has it already
            ours = cache_stems.get((d, name))
            if ours is None:
                continue  # the cache has no such group: a lane candidate
            theirs = tree.get((d, name), {})
            # The pool copy of an earlier run is not the tree's own file.
            if same_files(ours, theirs):
                continue
            moved.append((index, gid, name, d))
            if apply:
                for ext, path in ours.items():
                    dst = os.path.join(content, d, rev, "%s.%s" % (name, ext))
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    shutil.copyfile(path, dst)
    if apply:
        out = out_path
        if os.path.isfile(stale):
            os.remove(stale)
        if moved:
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "w", encoding="latin-1", newline="\n") as f:
                f.write("// Generated by tools/pack_pure_split.py: asset groups whose tree file\n"
                        "// differs from the %s cache's. The cache's version is <dir>/%s/<name>;\n"
                        "// `pack_revconfig_init.py --pure-assets <this file>` names it in the\n"
                        "// pure layout's pack files; a tree client packs the tree's file.\n"
                        "// `<index> <group> <name> <dir>`.\n\n" % (rev, rev)
                        + "".join("%d %d %s %s\n" % m for m in moved))
        elif os.path.isfile(out):
            os.remove(out)
    return moved


# ---- statements ----------------------------------------------------------------

STATEMENT_SUFFIXES = (".groups", ".encoding", ".long.vars", ".xteas.json")


def split_statements(content, unpack, rev, apply):
    """What `cachepack unpack` states about the revision's cache that no payload
    says (cp_exact.h, cp_order.h): pack/<rev>/<stem>.groups, 8_sprites.encoding,
    12_clientscripts.long.vars, 5_maps.xteas.json, and configs/<rev>/all.<type>.order.
    Copied from the unpack beside the pack revconfig, where an exact build
    (torirspack build --exact) reads them. Returns (files, files that differ)."""
    pairs = []
    src = os.path.join(unpack, "pack", rev)
    if os.path.isdir(src):
        for n in sorted(os.listdir(src)):
            if n.endswith(STATEMENT_SUFFIXES):
                pairs.append((os.path.join(src, n), os.path.join(content, "pack", rev, n)))
    src = os.path.join(unpack, "configs", rev)
    if os.path.isdir(src):
        for n in sorted(os.listdir(src)):
            if n.endswith(".order"):
                pairs.append((os.path.join(src, n), os.path.join(content, "configs", rev, n)))
    differ = []
    for a, b in pairs:
        with open(a, "rb") as f:
            data = f.read()
        have = None
        if os.path.isfile(b):
            with open(b, "rb") as f:
                have = f.read()
        if have == data:
            continue
        differ.append(os.path.relpath(b, content))
        if apply:
            os.makedirs(os.path.dirname(b), exist_ok=True)
            with open(b, "wb") as f:
                f.write(data)
    return len(pairs), differ


# ---- gamevals ------------------------------------------------------------------

def split_gamevals(content, cache, rev, apply):
    """Every group of the cache's gameval index (24), stated as the unpack
    states its raw ones (cachepack cp_names_export_raw_gamevals): the group's
    stored bytes, `gamevals/<rev>/<name>.bin`, and its file ids,
    `<name>.memberpack`. The names in index 24 are the cache's statement (which
    ids are named, and how: `icon_sailing_docks_18x18,60`), not something the
    tree derives; a pure layout names these files (pack_revconfig_init.py
    --pure) and a tree-client layout writes its gamevals from the tree's names.
    Returns (groups, files written)."""
    sys.path.insert(0, HERE)
    import pack_client_records_compare as cmp
    import pack_revconfig_init as init
    names = dict(init.gameval_groups(content))
    c = cmp.Cache(cache)
    table = c.tables.get(24, {})
    written = 0
    for group in sorted(table):
        name = names.get(group, "gameval_%d" % group)
        stem = os.path.join(content, "gamevals", rev, name)
        outs = [(stem + ".bin", c.stored(24, group))]
        children = table[group][1]
        if children:
            outs.append((stem + ".memberpack",
                         "".join("%d=record_%d\n" % (i, i) for i in children).encode()))
        for path, data in outs:
            if os.path.isfile(path):
                with open(path, "rb") as f:
                    if f.read() == data:
                        continue
            written += 1
            if apply:
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, "wb") as f:
                    f.write(data)
    return len(table), written


# ---- the server-half check -----------------------------------------------------

def server_pack(cachepack, content, out, types):
    if os.path.isdir(out):
        shutil.rmtree(out)
    cmd = [cachepack, "pack", "--src", content, "--server-only", "--server-out", out,
           "--force"]
    if types:
        cmd += ["--types", ",".join(types)]
    run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         universal_newlines=True)
    if run.returncode != 0:
        sys.stderr.write(run.stdout[-4000:])
        raise SystemExit("pack_pure_split: cachepack pack --server-only failed (%d)"
                         % run.returncode)


def server_groups(path):
    sys.path.insert(0, HERE)
    from pack_cache_compare import Dat2
    dat = Dat2(path)
    out = {}
    for index in dat.indexes():
        for group, entry in dat.entries(index).items():
            out[(index, group)] = dat.read(index, group, entry)
    return out


def server_differences(before, after):
    a, b = server_groups(before), server_groups(after)
    return sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))


# ---- main ----------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--rev", default="osrs243")
    ap.add_argument("--types", help="comma-separated config types (default: every all.<type>)")
    ap.add_argument("--cachepack", default=DEFAULT_CACHEPACK)
    ap.add_argument("--work", help="scratch directory (kept)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="report only (the default)")
    mode.add_argument("--apply", action="store_true", help="write the files")
    ap.add_argument("--no-verify", action="store_true",
                    help="with --apply: skip the server pack before/after comparison")
    ap.add_argument("--list", type=int, default=3, help="examples per type")
    ap.add_argument("--no-assets", action="store_true",
                    help="config records only: no asset unpack or comparison")
    ap.add_argument("--built", help="a client cache built from the tree: only an asset "
                                    "group it holds differently from --cache is taken from "
                                    "the cache's unpack (a source file whose spelling differs "
                                    "but packs the same, a decompiled clientscript, is left "
                                    "alone). Without it the asset groups are only reported")
    args = ap.parse_args()

    content = os.path.abspath(args.content)
    configs = os.path.join(content, "configs")
    work = os.path.abspath(args.work) if args.work else tempfile.mkdtemp(prefix="pure_split_")
    unpack_dir = os.path.join(work, "unpack")
    types = args.types.split(",") if args.types else None

    renamed = pure_unpack(args.cachepack, os.path.abspath(args.cache), args.rev, content,
                          unpack_dir, types, not args.no_assets)
    if renamed:
        print("note: the unpack added names to %s (ids the tree's tables do not name); "
              "the tree's tables are kept" % ", ".join(renamed))

    respell = component_respeller(content, unpack_dir)
    if respell:
        print("note: %d component name(s) of the cache are spelled the tree's way "
              "(its interfaces/<name>.compack renames them)" % respell.count)

    plan = []
    total_moved = 0
    failed = False
    for name in sorted(os.listdir(os.path.join(unpack_dir, "configs"))):
        if not name.startswith("all.") or name.count(".") != 1:
            continue
        ty = name[4:]
        if types and ty not in types:
            continue
        mine = os.path.join(configs, name)
        if not os.path.isfile(mine):
            continue
        pure_text = read_text(os.path.join(unpack_dir, "configs", name))
        if respell:
            pure_text, respelled = respell_text(pure_text, respell)
            if respelled:
                print("  %-11s %d line(s) name a component the tree renamed" % (ty, respelled))
        tree_text = read_text(mine)
        edits_path = os.path.join(configs, "%s.%s" % (EDITS, ty))
        old_edits = read_text(edits_path) if os.path.isfile(edits_path) else None
        try:
            new_all, edits, stats = split_type(tree_text, pure_text)
        except ValueError as e:
            print("pack_pure_split: %s: %s" % (ty, e), file=sys.stderr)
            failed = True
            continue
        if old_edits is not None:
            # A type split before: what all.<type> states now beyond the cache
            # (another branch's commit to it since) is newer than the edits
            # file, so it wins field by field over the file's lines.
            _, old_blocks = parse_blocks(old_edits)
            drift = sum(1 for _ in edits)
            edits, shadowed = fold_edits(old_blocks, edits)
            if drift:
                print("  %-11s all.%s states %d record(s) beyond the cache again; folded "
                      "under %s" % (ty, ty, drift, os.path.basename(edits_path)))
            if shadowed:
                print("  %-11s   %d of those line(s) are hidden by %s's own (as the "
                      "packer already merged them)" % (ty, shadowed,
                                                        os.path.basename(edits_path)))
            stats["changed"], stats["tree_only"], stats["lines"] = drift, 0, 0
        if stats["unexpressible"]:
            failed = True
            print("pack_pure_split: %s: %d record(s) the merge cannot express:"
                  % (ty, len(stats["unexpressible"])), file=sys.stderr)
            for u in stats["unexpressible"][:args.list]:
                print("    " + u, file=sys.stderr)
        moved = stats["changed"] + stats["tree_only"]
        total_moved += moved
        print("  %-11s %6d records: %5d differ (%d lines), %4d only the tree's, "
              "%4d only the cache's" % (ty, stats["records"], stats["changed"], stats["lines"],
                                        stats["tree_only"], stats["cache_only"]))
        for n, l in edits[:args.list]:
            print("        [%s] %s%s" % (n, "  ".join("%s=%s" % kv for kv in l[:5]),
                                         " ..." if len(l) > 5 else ""))
        if tree_text != pure_text:
            plan.append((ty, mine, new_all, edits_path, edits, tree_text, old_edits))

    moved_assets = []
    pending_files = 0
    if not args.no_assets and not failed:
        wrong = built_differs(os.path.abspath(args.built), os.path.abspath(args.cache)) \
            if args.built else None
        moved_assets = split_assets(content, unpack_dir, args.rev,
                                    args.apply and wrong is not None, wrong)
        if wrong is not None:
            print("  assets      the built client differs from the cache in %d asset group(s)"
                  % sum(len(v) for v in wrong.values()))
        kinds = {}
        for index, _, _, d in moved_assets:
            kinds[(index, d)] = kinds.get((index, d), 0) + 1
        for (index, d), n in sorted(kinds.items()):
            print("  assets      index %d (%s/): %d group(s) differ from the cache; its "
                  "version is %s/%s/<name>" % (index, d, n, d, args.rev))
        for m in moved_assets[:args.list * 4]:
            print("        %d/%d %s" % (m[0], m[1], m[2]))

    if not args.no_assets and not failed:
        count, stale = split_statements(content, unpack_dir, args.rev, args.apply)
        print("  statements  %d file(s) of the cache's tables, encodings and orders "
              "(pack/%s/, configs/%s/): %d %s%s"
              % (count, args.rev, args.rev, len(stale),
                 "written" if args.apply else "differ from the tree's",
                 (": " + " ".join(stale[:6])) if stale and not args.apply else ""))
        pending_files = len(stale)
        groups, changed = split_gamevals(content, os.path.abspath(args.cache), args.rev,
                                         args.apply)
        pending_files += changed
        print("  gamevals    %d group(s) of the cache's index 24 stated as gamevals/%s/<name>.bin"
              " (%d file(s) %s)" % (groups, args.rev, changed,
                                    "written" if args.apply else "would change"))

    if failed:
        print("RESULT: refused (see above)")
        return 1
    if not args.apply:
        print("RESULT: %s" % ("pure" if not plan and not moved_assets else
                              "%d record(s) of %d type(s) would move to configs/%s.<type>; "
                              "%d asset group(s) differ"
                              % (total_moved, len(plan), EDITS, len(moved_assets))))
        return 0 if not plan and not pending_files else 1

    before = os.path.join(work, "server_before")
    after = os.path.join(work, "server_after")
    split_types = [ty for ty, *_ in plan]
    if not args.no_verify and plan:
        server_pack(args.cachepack, content, before, split_types)
    header = ("// Generated by tools/pack_pure_split.py: what this tree states differently\n"
              "// from the %s cache's records (configs/all.%%s is that cache's unpack).\n"
              "// Merges directly above the export, below every other layer, when the\n"
              "// pack revconfig's [sources] edits names it (cachepack\n"
              "// cp_merge_rank_for). A pure client is all.%%s alone. Regenerate\n"
              "// rather than edit.\n\n" % args.rev)
    for ty, mine, new_all, edits_path, edits, _, _ in plan:
        with open(mine, "w", encoding="latin-1", newline="\n") as f:
            f.write(new_all)
        if edits:
            with open(edits_path, "w", encoding="latin-1", newline="\n") as f:
                f.write(header % (ty, ty) + write_blocks(edits))
    if not args.no_verify and plan:
        server_pack(args.cachepack, content, after, split_types)
        diff = server_differences(before, after)
        # Group 193 (RSCACHE_SERVERPACK_CLIENT_IDS) is each type's client-visible
        # id list: a record only the tree has is no longer the client's once it
        # leaves the export (rule 2), so that list may shrink. Records may not.
        ids = [k for k in diff if k[0] == CLIENT_IDS_GROUP]
        diff = [k for k in diff if k[0] != CLIENT_IDS_GROUP]
        if ids:
            print("server pack: client-id list(s) changed for config group(s) %s: the "
                  "tree's own records are not the client's any more"
                  % [k[1] for k in ids])
        if diff:
            print("pack_pure_split: the server pack differs after the split in %d group(s) "
                  "%s; the tree is put back" % (len(diff), diff[:10]), file=sys.stderr)
            for ty, mine, _, edits_path, _, tree_text, old_edits in plan:
                with open(mine, "w", encoding="latin-1", newline="\n") as f:
                    f.write(tree_text)
                if old_edits is not None:
                    with open(edits_path, "w", encoding="latin-1", newline="\n") as f:
                        f.write(old_edits)
                elif os.path.isfile(edits_path):
                    os.remove(edits_path)
            print("RESULT: refused")
            return 1
        print("server pack: every group equal before and after (%d type(s))" % len(plan))
    if not args.work:
        shutil.rmtree(work, ignore_errors=True)
    print("RESULT: %d record(s) of %d type(s) moved to configs/%s.<type>; %d asset "
          "group(s) the pure client takes from <dir>/%s/" % (total_moved, len(plan), EDITS,
                                                          len(moved_assets), args.rev))
    return 0


if __name__ == "__main__":
    sys.exit(main())
