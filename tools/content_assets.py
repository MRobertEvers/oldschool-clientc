#!/usr/bin/env python3
"""Unpack a revision's cache into the content tree's shared asset folders.

    python3 tools/content_assets.py --rev osrs1 --cache cache.osrs1 \\
        --content <tree> [--cachepack <binary>] [--force] [--check]

Assets are filed by kind and by the first Jagex cache they appeared in
(docs/PACK_REVCONFIG.md, "First seen: one folder per kind, one subfolder per
revision"): `models/osrs1/` holds the models OS1's cache has, `models/osrs243/`
the ones 243 added, and every revision's pack names its groups there. The
revisions, oldest first, are REVISIONS. This command runs
`cachepack unpack --rev <rev> --assets` into a scratch directory and files
what it wrote into the tree:

  - Each index's groups (one line of the unpack's `pack/<rev>/<n>_<index>.pack`:
    `id=name`, the group's files being `<kind>/<name>.*` or `<kind>/<name>/`).
    A group whose files are byte for byte a group already in `<kind>/<r>/`,
    for `<rev>` or a revision before it, is not written: its line names that
    group's files, `id=<name> file("<r>/<path>")`. Nothing at the top of
    `<kind>/` and nothing a later revision brought is pooled: an asset lives
    in the folder of the first cache it was seen in.
    A new group is written to `<kind>/<rev>/<name>...` and named the same way.
    Nothing outside `<kind>/<rev>/` is written, so nothing already in the pool
    is renamed or replaced.
  - The line's own name stays the unpack's: it is the record's symbol (what
    a clientscript or a config record calls it), and `file("...")` is only
    where its bytes are; cachepack, sscompile and the server read the file
    from it (the revconfig's `[sources] names = revision`).
  - Config records are per revision: the unpack's `configs/` is
    `configs/<rev>/`, whole, with its config group list as
    `configs/<rev>/groups.pack` (the generator writes `pack/<rev>/2_configs.pack`).
  - The pack files go to `pack/<rev>/<n>_<index>.pack`, the unpack's
    `meta.ini` to `pack/<rev>/meta.ini`, and the unpack's statements (each
    index's `<stem>.groups`, `8_sprites.encoding`, `12_clientscripts.long.vars`,
    the map keys `5_maps.xteas.json`; the opcode orders
    `configs/<rev>/all.<type>.order`) beside them, as the unpack wrote them.

Every folder it writes (`<kind>/<rev>/`, `configs/<rev>/`, `pack/<rev>/`)
holds `.revision`: no walk of the tree enters a folder that has one, so the
tree's own build reads the same files with the revision there or not.

`pack/<rev>/assets.manifest` lists every file this command wrote, with its
sha256, under a header naming the revision and the cache's dat2 size:

  - A second run on the same cache changes nothing (no file is rewritten).
  - A written file that no longer matches the manifest (edited, removed) is
    refused, with the first paths that differ, unless `--force`.

`--check` verifies the written files against the manifest and writes nothing.
"""

import argparse
import bz2
import hashlib
import os
import re
import shutil
import subprocess
import sys
import zlib

import name_ids

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_CACHEPACK = os.path.join(ROOT, "3rd", "rscache", "tools", "cachepack", "cachepack")
MANIFEST = "assets.manifest"
PACK_FILE = re.compile(r"^(\d+)_([a-z0-9_]+)\.pack$")
LINE = re.compile(r"^(\d+)=(\S+)(.*)$")


def die(message):
    sys.exit("content_assets: " + message)


def file_hash(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def rel_files(root):
    """Every file under `root`, '/'-joined relative paths, sorted."""
    out = []
    for parent, dirs, files in os.walk(root):
        dirs.sort()
        for name in files:
            out.append(os.path.relpath(os.path.join(parent, name), root).replace(os.sep, "/"))
    out.sort()
    return out


def groups_of(files):
    """stem -> [suffix]: a file `a/b.x.y` is stem `a/b` with suffix `.x.y`;
    a file `a/b/0.bmp` is also stem `a/b` with suffix `/0.bmp` (a group
    that is a directory, as a sprite pack is)."""
    out = {}
    for rel in files:
        head, _, base = rel.rpartition("/")
        dot = base.find(".")
        if dot > 0:
            stem = (head + "/" if head else "") + base[:dot]
            out.setdefault(stem, []).append(base[dot:])
        if head:
            out.setdefault(head, []).append("/" + base)
    return out


def signature(root, stem, suffixes):
    return tuple(sorted((s, file_hash(os.path.join(root, stem + s))) for s in suffixes))


def kind_of(scratch, names):
    """The unpack folder an index's groups live in: the one holding its first
    names' files."""
    for kind in sorted(os.listdir(scratch)):
        path = os.path.join(scratch, kind)
        if kind in ("pack", "configs") or not os.path.isdir(path):
            continue
        for name in names[:3]:
            if os.path.isdir(os.path.join(path, name)):
                return kind
            parent, _, base = name.rpartition("/")
            d = os.path.join(path, parent)
            if os.path.isdir(d) and any(f.startswith(base + ".") for f in os.listdir(d)):
                return kind
    return None


def read_lines(path):
    with open(path, "r", encoding="utf-8") as f:
        return f.read().splitlines()


# ---- the cache's own group identifiers ----------------------------------------

def djb2(name):
    h = 0
    for c in name.encode("latin-1"):
        h = (h * 31 + c) & 0xFFFFFFFF
    return h - (1 << 32) if h & 0x80000000 else h


def cache_identifiers(cache):
    """{index: {group: identifier}} for every index whose reference table is
    named. The unpack names a group it has no name for `<kind>_<id>`; the line
    then has to carry the cache's identifier, or the built table hashes the
    stand-in name."""
    def read(idx, dat, group):
        e = idx[group * 6:group * 6 + 6]
        if len(e) < 6:
            return None
        size = int.from_bytes(e[0:3], "big")
        sector = int.from_bytes(e[3:6], "big")
        if sector == 0:
            return None
        out = bytearray()
        while len(out) < size:
            o = sector * 520
            n = min(512, size - len(out))
            out += dat[o + 8:o + 8 + n]
            sector = int.from_bytes(dat[o + 4:o + 7], "big")
        return bytes(out)

    def unpack(raw):
        kind = raw[0]
        n = int.from_bytes(raw[1:5], "big")
        if kind == 0:
            return raw[5:5 + n]
        body = raw[9:9 + n]
        if kind == 1:
            return bz2.decompress(b"BZh1" + body)
        return zlib.decompress(body, 31)

    idx_path = os.path.join(cache, "main_file_cache.idx255")
    if not os.path.isfile(idx_path):
        die("%s has no reference tables (main_file_cache.idx255)" % cache)
    with open(idx_path, "rb") as f:
        idx = f.read()
    with open(os.path.join(cache, "main_file_cache.dat2"), "rb") as f:
        dat = f.read()
    tables = {}
    for index in range(len(idx) // 6):
        raw = read(idx, dat, index)
        if raw is None:
            continue
        b = unpack(raw)
        proto = b[0]
        p = 5 if proto >= 6 else 1
        flags = b[p]
        p += 1
        if not flags & 1:
            continue

        def num(q):
            if proto >= 7 and b[q] >= 128:
                return int.from_bytes(b[q:q + 4], "big") & 0x7FFFFFFF, q + 4
            if proto >= 7:
                return int.from_bytes(b[q:q + 2], "big"), q + 2
            return int.from_bytes(b[q:q + 2], "big"), q + 2
        count, p = num(p)
        ids = []
        last = 0
        for _ in range(count):
            d, p = num(p)
            last += d
            ids.append(last)
        names = {}
        for i, gid in enumerate(ids):
            v = int.from_bytes(b[p + 4 * i:p + 4 * i + 4], "big", signed=True)
            names[gid] = v
        tables[index] = names
    return tables


def hash_field(name, where, identifier, known=()):
    """(what a pack line adds so the built table holds `identifier`, the
    group's own name when that is one). Nothing when the line's name already
    hashes to it; else a name that does -- the pool file the bytes are shared
    with, or `known` (the tree's name for the same id): a plain identifier is
    the group's name, Jagex's own (`q8_full`), and needs no field; any other
    is `hashname("scape main")`. Else the number itself."""
    if identifier == 0 or djb2(name) == identifier:
        return "", None
    stem = where.rsplit("/", 1)[-1]
    for candidate in (name.replace("_", " "), stem, stem.replace("_", " ")) + tuple(known):
        if candidate and djb2(candidate) == identifier:
            if OWN_NAME.match(candidate):
                return "", candidate
            return ' hashname("%s")' % candidate, None
    return " hashcode(%d)" % identifier, None


OWN_NAME = re.compile(r"^[a-z_][a-z0-9_]*$")

# The Jagex revisions the tree files assets for, earliest first: an asset is
# stored in `<kind>/<rev>/` of the earliest whose cache its bytes appeared in
# (docs/PACK_REVCONFIG.md, "First seen"). Unpacking a revision reuses what an
# earlier one stored and writes only new bytes to its own folder.
REVISIONS = ["osrs1", "osrs243"]


def revisions_through(rev):
    """The revisions whose folders an unpack of `rev` dedupes against: every
    earlier one, then `rev` itself."""
    if rev not in REVISIONS:
        die("%s is not a revision the tree files assets for (REVISIONS: %s)"
            % (rev, " ".join(REVISIONS)))
    return REVISIONS[:REVISIONS.index(rev) + 1]


def plan(scratch, content, rev, identifiers):
    """{relpath under content: source path or bytes} for everything this
    revision's unpack puts in the tree, and per-index counts."""
    out = {}
    report = []
    pool_index = {}
    matched = set()
    # Groups whose name the cache's own hash gives back: {unpack name: name}.
    own = {}
    # The scratch unpack ran with --rev: its names folder is pack/<rev>/.
    pack_dir = os.path.join(scratch, "pack", rev)
    for pack_name in sorted(os.listdir(pack_dir)):
        m = PACK_FILE.match(pack_name)
        if not m:
            continue
        lines = read_lines(os.path.join(pack_dir, pack_name))
        entries = [(i, LINE.match(l)) for i, l in enumerate(lines)]
        names = [e.group(2) for _, e in entries if e]
        if m.group(2) == "configs":
            # The config groups' list is the revision's records' too: it goes
            # with them, and the generator writes the pack file that gives
            # each group its tables.
            out["configs/%s/groups.pack" % rev] = ("\n".join(lines) + "\n").encode()
            continue
        table = identifiers.get(int(m.group(1)), {})
        tree_pack = read_ids(os.path.join(name_ids.tree_pack(content), pack_name))
        kind = kind_of(scratch, names)
        if kind is None:
            die("%s: no unpack folder holds its groups" % pack_name)
        src_root = os.path.join(scratch, kind)
        src_groups = groups_of(rel_files(src_root))
        pool_root = os.path.join(content, kind)
        if kind not in pool_index:
            # First seen (docs/PACK_REVCONFIG.md): the groups of the earlier
            # revisions' folders, and this revision's own (a second run finds
            # what the first one wrote), by signature. Nothing else in
            # `<kind>/` is looked at: a later revision's folder, a world's, or
            # anything left at the top is not where an earlier cache's bytes are.
            index = {}
            wanted = set(tuple(sorted(s)) for s in src_groups.values())
            for r in revisions_through(rev):
                root = os.path.join(pool_root, r)
                if not os.path.isdir(root):
                    continue
                pool_groups = groups_of(rel_files(root))
                # Only stems whose suffix set some unpack group has: hashing
                # the whole pool is what this would otherwise cost.
                for stem in sorted(pool_groups):
                    suf = pool_groups[stem]
                    if tuple(sorted(suf)) in wanted:
                        index.setdefault(signature(root, stem, suf), "%s/%s" % (r, stem))
            pool_index[kind] = index
        index = pool_index[kind]
        reused = written = 0
        new_lines = []
        for i, e in entries:
            if not e:
                new_lines.append(lines[i])
                continue
            gid, name, rest = e.group(1), e.group(2), e.group(3)
            suf = src_groups.get(name)
            if not suf:
                die("%s: group %s (%s) has no files in %s/" % (pack_name, gid, name, kind))
            sig = signature(src_root, name, suf)
            where = index.get(sig)
            if where is not None:
                # Bytes already in the pool are the pool's file, as they are:
                # never renamed below (another revision's line may name it).
                matched.update("%s/%s%s" % (kind, where, s) for s in suf)
            if where is not None and not where.startswith(rev + "/"):
                reused += 1
            else:
                where = where or "%s/%s" % (rev, name)
                index[sig] = where
                for s in suf:
                    out["%s/%s%s" % (kind, where, s)] = os.path.join(src_root, name + s)
                written += 1
            # The cache's name hash, when the line's name does not hash to it,
            # is on the line before file(): `hashname("...")` or `hashcode(N)`
            # (3rd/rscache/src/rscache_packline.h).
            field = ""
            if int(gid) in table and "hashname(" not in rest and "hashcode(" not in rest:
                known = [tree_pack[int(gid)]] if int(gid) in tree_pack else []
                field, own_name = hash_field(name, where, table[int(gid)], known)
                if own_name and own_name != name and own_name not in names:
                    own[name] = own_name
                    name = own_name
                elif own_name and own_name != name:
                    field = ' hashname("%s")' % own_name
            new_lines.append("%s=%s%s%s file(\"%s\")" % (gid, name, field, rest, where))
        # The folder the `file("...")` paths are in: every reader of the line.
        new_lines.insert(0, "// files: %s/" % kind)
        out["pack/%s/%s" % (rev, pack_name)] = ("\n".join(new_lines) + "\n").encode()
        report.append("  %-22s %-11s %6d group(s): %6d already in %s/, %6d new in %s/%s/"
                      % (pack_name, kind, reused + written, reused, kind, written, kind, rev))
    # The unpack's records, and its statements about them (configs/<rev>/
    # all.<type>.order: the stored opcode order), into one folder.
    for rel in rel_files(os.path.join(scratch, "configs")):
        dst = rel[len(rev) + 1:] if rel.startswith(rev + "/") else rel
        out["configs/%s/%s" % (rev, dst)] = os.path.join(scratch, "configs", rel)
    # The unpack's statements beside its pack files (pack/<rev>/: each index's
    # <stem>.groups, 8_sprites.encoding, 12_clientscripts.long.vars,
    # 5_maps.xteas.json, the map keys), keyed by group id: copied as they are.
    # The pack files themselves were rewritten above.
    for rel in rel_files(pack_dir):
        if "/" not in rel and PACK_FILE.match(rel):
            continue
        out["pack/%s/%s" % (rev, rel)] = os.path.join(pack_dir, rel)
    out["pack/%s/meta.ini" % rev] = os.path.join(scratch, "meta.ini")
    # Each folder this revision writes is marked as the revision's own: no
    # walk of the tree (cachepack's record roots, sscompile, the server
    # pack's inputs, spawns) enters it, so another revision's build is the
    # same with it there or not.
    for top in sorted(set(rel.split("/")[0] for rel in out)):
        out["%s/%s/.revision" % (top, rev)] = ("%s\n" % rev).encode()
    rename = tree_names(scratch, content, rev, report)
    if own:
        report.append("  names: %d group(s) named by the cache's own name hash" % len(own))
        for old, new in own.items():
            rename.setdefault(old, new)
    for rel in sorted(out):
        src = out[rel]
        text_file = rel.startswith("configs/%s/" % rev) and not rel.endswith((".bin", ".memberpack"))
        text_file = text_file or (rel.startswith(("interfaces/%s/" % rev, "scripts/%s/" % rev))
                                  and rel.endswith(TEXT_SUFFIXES))
        text_file = text_file or rel.startswith("pack/%s/3_interfaces" % rev) or \
            rel.startswith("configs/%s/groups" % rev)
        if not text_file or rel in matched:
            continue
        data = src if isinstance(src, bytes) else open(src, "rb").read()
        interface = None
        if rel.startswith("interfaces/%s/" % rev):
            interface = os.path.basename(rel).split(".")[0]
        if rel.startswith("pack/"):
            # The line's name is the symbol; the file("...") path is not.
            lines = []
            for line in data.decode("latin-1").split("\n"):
                m = LINE.match(line)
                if m and m.group(2) in rename:
                    line = "%s=%s%s" % (m.group(1), rename[m.group(2)], m.group(3))
                lines.append(line)
            out[rel] = "\n".join(lines).encode("latin-1")
            continue
        out[rel] = renamed_text(data.decode("latin-1"), rename, interface).encode("latin-1")
    return out, report


# ---- names from the tree's own revision ---------------------------------------
#
# A revision with no gameval index names its records by id (`npc_0`). Where a
# record is plainly the same thing as one the tree already names (the tree's
# configs/ and interfaces/ are 243's), it takes that name, so a script ported
# from the tree reads like its source. "Plainly the same", per type:
#
#   npc, obj, loc  the same id and the same display name (`name=`), or a
#                  display name exactly one record has on each side, or the
#                  same display name and look (first model, recolours, size), the
#                  tree's lowest id of those (the original its copies were
#                  made from); an npc also by its look alone
#   inv            the same id and the same size
#   seq            the same id and the same frame delays (frame groups were
#                  renumbered)
#   varp           the same id (the tree's names state it: `varp_tutorial`)
#   varbit         the same id, base var and bit range
#   interface      the same id, and at least half of its components the same
#                  type and size at the same index; each such component takes
#                  the tree's component name
#
# Everything else keeps its id name. The rename is applied to every text file
# the revision writes (its records, member indexes, interfaces, clientscripts)
# and to its pack lines' names; ids, and so the packed bytes, do not change.

IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]*(?::[A-Za-z_][A-Za-z0-9_]*)?")
TEXT_SUFFIXES = (".if", ".compack", ".cs2")
# Names that are also words of the script languages (a type, a trigger's
# subject class): the tree's inv 93 is `inv`, and `{inv}` in a clientscript's
# transmit list means something else. Such a record keeps its id name.
RESERVED = {"inv", "obj", "npc", "loc", "stat", "enum", "int", "string", "component",
            "interface", "graphic", "seq", "coord", "boolean", "struct", "param",
            "category", "model", "synth", "namedobj", "varp", "varbit", "spotanim",
            "idk", "fontmetrics", "mapelement", "dbrow", "dbtable", "char", "long"}


def read_records(path):
    """{name: {key: value}} of a `[name]` / `key=value` file."""
    out = {}
    cur = None
    if not os.path.isfile(path):
        return out
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("[") and line.endswith("]"):
                cur = out.setdefault(line[1:-1], {})
            elif cur is not None and "=" in line and not line.startswith("//"):
                k, _, v = line.partition("=")
                cur.setdefault(k, v)
    return out


def seq_delays(path, records):
    """Each seq record's frame delays, as `delays` (a seq states one `frame=`
    line per frame, which read_records keeps only the first of)."""
    if not os.path.isfile(path):
        return
    cur = None
    delays = {}
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            line = line.rstrip("\n")
            if line.startswith("[") and line.endswith("]"):
                cur = line[1:-1]
            elif cur is not None and line.startswith("frame="):
                delays.setdefault(cur, []).append(line.rpartition(",")[2])
    for name, d in delays.items():
        records.setdefault(name, {})["delays"] = ",".join(d)


def read_ids(path):
    """{id: name} of an `id=name` file."""
    out = {}
    if not os.path.isfile(path):
        return out
    with open(path, "r", encoding="latin-1") as f:
        for line in f:
            m = LINE.match(line.strip())
            if m:
                out[int(m.group(1))] = m.group(2)
    return out


def same_record(ty, a, b, a_ids_to_tree):
    if ty in ("npc", "obj", "loc"):
        name = a.get("name")
        return name not in (None, "", "null", "default") and name == b.get("name")
    if ty == "inv":
        return a.get("size") is not None and a.get("size") == b.get("size")
    if ty == "varp":
        return True
    if ty == "seq":
        # Frame groups were renumbered; the timing is the animation's own.
        return a.get("delays") is not None and a.get("delays") == b.get("delays")
    if ty == "varbit":
        return (a.get("startbit"), a.get("endbit")) == (b.get("startbit"), b.get("endbit")) \
            and a_ids_to_tree.get(a.get("basevar")) == b.get("basevar")
    return False


def interface_blocks(if_path, compack_path):
    """{component id: (name, type, width, height)} of an interface."""
    names = read_ids(compack_path)
    recs = read_records(if_path)
    out = {}
    for cid, name in names.items():
        r = recs.get(name, {})
        out[cid] = (name, r.get("type"), r.get("width", "0"), r.get("height", "0"))
    return out


def tree_names(scratch, content, rev, report):
    """{old name: new name}, qualified component names included."""
    rename = {}
    for ty in ("varp", "varbit", "inv", "seq", "npc", "obj", "loc"):
        taken = set()
        mine_ids = read_ids(os.path.join(scratch, "configs", rev, "all.%s.compack" % ty))
        tree_ids = read_ids(os.path.join(name_ids.tree_configs(content), "all.%s.compack" % ty))
        if not mine_ids or not tree_ids:
            continue
        mine = read_records(os.path.join(scratch, "configs", rev, "all.%s" % ty))
        tree = read_records(os.path.join(name_ids.tree_configs(content), "all.%s" % ty))
        if ty == "seq":
            seq_delays(os.path.join(scratch, "configs", rev, "all.seq"), mine)
            seq_delays(os.path.join(name_ids.tree_configs(content), "all.seq"), tree)
        count = 0
        for i, old in sorted(mine_ids.items()):
            new = tree_ids.get(i)
            if new is None or new in taken or new in mine_ids.values() or new in RESERVED:
                continue
            if same_record(ty, mine.get(old, {}), tree.get(new, {}), rename):
                rename[old] = new
                taken.add(new)
                count += 1
        by_id = count
        by_look = 0
        if ty in ("npc", "obj", "loc"):
            # Ids moved between revisions (OS1's npc 0 is Hans; 243's is not):
            # a display name that only one record has on each side is the
            # same thing too.
            def unique(records, ids):
                seen = {}
                for nm in ids.values():
                    dn = records.get(nm, {}).get("name")
                    if dn not in (None, "", "null", "default"):
                        seen.setdefault(dn, []).append(nm)
                return {dn: v[0] for dn, v in seen.items() if len(v) == 1}
            mine_u = unique(mine, mine_ids)
            tree_u = unique(tree, tree_ids)
            for dn in sorted(mine_u):
                old, new = mine_u[dn], tree_u.get(dn)
                if new is None or old in rename or new in taken or new in mine_ids.values() \
                        or new in RESERVED:
                    continue
                rename[old] = new
                taken.add(new)
                count += 1
            by_name = count - by_id
            # A record the tree has several copies of (Tutorial Island's
            # guides, and the later tutorials' copies of them): the same
            # display name and the same look, the tree's lowest id -- the
            # original the copies were made from. For npcs, the look alone
            # when the display name changed (RuneScape Guide is the tree's
            # Gielinor Guide).
            def first_by(records, ids, key):
                out = {}
                for i, nm in sorted(ids.items()):
                    k = key(records.get(nm, {}))
                    if k is not None:
                        out.setdefault(k, []).append(nm)
                return out

            def look(r):
                if ty == "npc":
                    # The first model, the size and the recolours: Jagex
                    # re-dressed npcs (the models after the first) without
                    # making them someone else.
                    if r.get("model1") in (None, "default"):
                        return None
                    return (r.get("model1"), r.get("size"),
                            tuple(sorted((k, v) for k, v in r.items()
                                         if k.startswith("recol") and k != "recolall")))
                sig = tuple(sorted((k, v) for k, v in r.items()
                                   if k.startswith(("model", "recol", "retex")) or k == "size"))
                return sig if any(k.startswith("model") for k, _ in sig) else None

            def named_look(r):
                s = look(r)
                dn = r.get("name")
                return None if s is None or dn in (None, "", "null", "default") else (dn, s)

            keys = [named_look] + ([look] if ty == "npc" else [])
            for key in keys:
                tree_k = first_by(tree, tree_ids, key)
                mine_k = first_by(mine, mine_ids, key)
                for k, olds in sorted(mine_k.items()):
                    if len(olds) != 1 or olds[0] in rename or k not in tree_k:
                        continue
                    new = next((n for n in tree_k[k] if n not in taken
                                and n not in mine_ids.values() and n not in RESERVED), None)
                    if new is None:
                        continue
                    rename[olds[0]] = new
                    taken.add(new)
                    count += 1
            by_look = count - by_id - by_name
        report.append("  names: %-9s %6d of %6d take the tree's name (%d by id, %d by a "
                      "display name unique on both sides, %d by look)"
                      % (ty, count, len(mine_ids), by_id, count - by_id - by_look, by_look))
    mine_ifs = read_ids(os.path.join(scratch, "pack", rev, "3_interfaces.pack"))
    tree_ifs = read_ids(os.path.join(name_ids.tree_pack(content), "3_interfaces.pack"))
    named = coms = 0
    taken = set()
    for i, old in sorted(mine_ifs.items()):
        new = tree_ifs.get(i)
        if new is None or new in taken or new in RESERVED:
            continue
        a = interface_blocks(os.path.join(scratch, "interfaces", old + ".if"),
                             os.path.join(scratch, "interfaces", old + ".compack"))
        tree_if = name_ids.asset_path(content, "interfaces", new)
        b = interface_blocks(tree_if + ".if", tree_if + ".compack")
        same = [c for c in a if c in b and a[c][1:] == b[c][1:]]
        if not a or 2 * len(same) < len(a):
            continue
        rename[old] = new
        taken.add(new)
        named += 1
        for c in same:
            if a[c][0] != b[c][0]:
                rename["%s:%s" % (old, a[c][0])] = "%s:%s" % (new, b[c][0])
                rename[(old, a[c][0])] = b[c][0]
                coms += 1
    report.append("  names: interface %6d of %6d take the tree's name (%d components)"
                  % (named, len(mine_ifs), coms))
    stated = stated_names(content, rev, mine_ifs, rename)
    if stated:
        report.append("  names: %d stated in pack/%s/%s" % (stated, rev, NAMES_FILE))
    return rename


# A revision's own statement of what one of its records is, where no rule above
# can see it (OS1's game frame is the tree's `toplevel` in role, not in shape):
# pack/<rev>/names.ini, hand-written.
#
#   [interface]
#   interface_548 = toplevel
#   [component]
#   interface_548:com_92 = chatmodal
NAMES_FILE = "names.ini"


def stated_names(content, rev, mine_ifs, rename):
    path = os.path.join(content, "pack", rev, NAMES_FILE)
    if not os.path.isfile(path):
        return 0
    section = None
    count = 0
    known = set(mine_ifs.values())
    for n, raw in enumerate(read_lines(path), 1):
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1]
            continue
        old, eq, new = (x.strip() for x in line.partition("="))
        if not eq or not old or not new:
            die("%s:%d: want `<unpack name> = <name>`" % (path, n))
        if section == "interface":
            if old not in known:
                die("%s:%d: %s is not one of this revision's interfaces" % (path, n, old))
            other = [k for k, v in rename.items() if v == new and k != old and k in known]
            if other or (new in known and new != old):
                die("%s:%d: %s is already this revision's name for %s"
                    % (path, n, new, (other or [new])[0]))
            rename[old] = new
        elif section == "component":
            group, colon, com = old.partition(":")
            if not colon or group not in known:
                die("%s:%d: %s is not `<interface>:<component>`" % (path, n, old))
            rename[old] = "%s:%s" % (rename.get(group, group), new)
            rename[(group, com)] = new
        else:
            die("%s:%d: a line outside [interface] / [component]" % (path, n))
        count += 1
    return count


def renamed_text(text, rename, interface=None):
    """`text` with every identifier in `rename` replaced; inside interface
    `interface`'s own files, its bare component names too."""
    def sub(m):
        tok = m.group(0)
        # `interface_589:5`: a component by number is the clientscript codec's
        # id form (it reads it lexically, in a hook's argument list too); a
        # renamed group before it would no longer encode.
        if text[m.end():m.end() + 1] == ":" and text[m.end() + 1:m.end() + 2].isdigit():
            return tok
        if tok in rename:
            return rename[tok]
        group, colon, com = tok.partition(":")
        if colon:
            if tok in rename:
                return rename[tok]
            return rename.get(group, group) + ":" + com
        if interface is not None and (interface, tok) in rename:
            return rename[(interface, tok)]
        return tok
    return IDENT.sub(sub, text)


def manifest_text(header, entries):
    return header + "\n" + "".join("%s  %s\n" % (h, rel) for rel, h in sorted(entries.items()))


def read_manifest(path):
    if not os.path.isfile(path):
        return None, {}
    lines = read_lines(path)
    entries = {}
    for line in lines[1:]:
        digest, _, rel = line.partition("  ")
        entries[rel] = digest
    return lines[0] if lines else "", entries


def differences(content, entries):
    out = []
    for rel, digest in sorted(entries.items()):
        path = os.path.join(content, rel)
        if not os.path.isfile(path):
            out.append("removed  " + rel)
        elif file_hash(path) != digest:
            out.append("edited   " + rel)
    return out


def content_hash(src):
    if isinstance(src, bytes):
        return hashlib.sha256(src).hexdigest()
    return file_hash(src)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--rev", required=True, help="the cachepack profile (osrs1)")
    ap.add_argument("--cache", required=True, help="the cache directory")
    ap.add_argument("--content", required=True, help="the content tree")
    ap.add_argument("--cachepack", default=DEFAULT_CACHEPACK)
    ap.add_argument("--force", action="store_true",
                    help="overwrite written files that no longer match the manifest")
    ap.add_argument("--check", action="store_true",
                    help="verify the written files against the manifest; write nothing")
    args = ap.parse_args()

    content = os.path.abspath(args.content)
    if not os.path.isdir(content):
        die("%s is not a directory" % args.content)
    manifest_path = os.path.join(content, "pack", args.rev, MANIFEST)
    _, old = read_manifest(manifest_path)

    if args.check:
        if not old:
            die("%s does not exist" % manifest_path)
        bad = differences(content, old)
        for line in bad[:20]:
            print(line)
        if bad:
            die("%d file(s) do not match %s" % (len(bad), manifest_path))
        print("content_assets: %d file(s) match %s" % (len(old), manifest_path))
        return

    bad = differences(content, old)
    if bad and not args.force:
        for line in bad[:20]:
            print(line)
        die("%d file(s) this command wrote were changed since; the unpack is not "
            "edited by hand. Pass --force to write them again" % len(bad))

    if not os.access(args.cachepack, os.X_OK):
        die("no cachepack at %s (make -C 3rd/rscache/tools)" % args.cachepack)
    dat2 = os.path.join(args.cache, "main_file_cache.dat2")
    if not os.path.isfile(dat2):
        die("%s has no main_file_cache.dat2" % args.cache)
    header = "# assets.manifest rev=%s dat2_size=%d" % (args.rev, os.path.getsize(dat2))

    scratch = os.path.join(os.path.dirname(content), ".%s.unpack.%d" % (args.rev, os.getpid()))
    shutil.rmtree(scratch, ignore_errors=True)
    os.makedirs(scratch)
    try:
        # From the cache's parent, by its base name: meta.ini records the
        # `--cache` argument, so the unpack is the same bytes whichever
        # directory and spelling the command is run with.
        cache = os.path.abspath(args.cache)
        run = subprocess.run(
            [os.path.abspath(args.cachepack), "unpack", "--cache", os.path.basename(cache),
             "--rev", args.rev, "--src", scratch, "--assets"],
            cwd=os.path.dirname(cache),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if run.returncode != 0:
            sys.stdout.write(run.stdout[-4000:])
            die("cachepack unpack failed (exit %d)" % run.returncode)
        out, report = plan(scratch, content, args.rev, cache_identifiers(cache))
        entries = {rel: content_hash(src) for rel, src in out.items()}
        wrote = 0
        for rel, src in sorted(out.items()):
            path = os.path.join(content, rel)
            if os.path.isfile(path) and file_hash(path) == entries[rel]:
                continue
            os.makedirs(os.path.dirname(path), exist_ok=True)
            if isinstance(src, bytes):
                with open(path, "wb") as f:
                    f.write(src)
            else:
                shutil.copyfile(src, path)
            wrote += 1
        # A file the previous run wrote that this one does not: gone from the
        # cache's unpack, so gone from the tree.
        removed = 0
        for rel in sorted(set(old) - set(entries)):
            path = os.path.join(content, rel)
            if os.path.isfile(path):
                os.remove(path)
                removed += 1
        text = manifest_text(header, entries)
        os.makedirs(os.path.dirname(manifest_path), exist_ok=True)
        if not os.path.isfile(manifest_path) or open(manifest_path).read() != text:
            with open(manifest_path, "w", encoding="utf-8") as f:
                f.write(text)
        for line in report:
            print(line)
        if wrote or removed:
            print("content_assets: %s: wrote %d file(s), removed %d, of %d"
                  % (args.rev, wrote, removed, len(entries)))
        else:
            print("content_assets: %s unchanged (%d files)" % (args.rev, len(entries)))
    finally:
        shutil.rmtree(scratch, ignore_errors=True)


if __name__ == "__main__":
    main()
