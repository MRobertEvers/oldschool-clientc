#!/usr/bin/env python3
"""`cachepack organize` on a small world written here (docs/ORGANIZE.md).

A revision (`osrs243`'s codec, its own tiny cache packed from text here) with
inv records in every shape organize meets, each stated ONCE, whole, in one
listed file (cp_merge.h), and a world over it:

  - a record the export states that a rule gives a home;
  - one the export states at the table's values: it stays in the raw dump;
  - one the export states with its server fields absent: MISSED;
  - a server-only record (no cache record) in a feature file, with comments
    above its block and keys and a trailing `// comment`;
  - a world (`fxw`) with a server-only record of its own.

Each world is packed (client --exact, server over the base cache) before and after
`organize --missed=keep`; then:
  1. every client group and every server group is byte for byte the same;
  2. `cachepack unpack --organized` regenerates the dump organize wrote, byte
     for byte, and finds no home block that says other than the cache;
  3. a home states every field, the comments are where they were, the export
     is gone, the lists name the homes;
  4. every line organize did not write is in organize.lines.tsv with a reason;
  5. a second run changes nothing (idempotent);
  6. `--missed=standard` writes the table's values for the missed record (and
     lists it); no --missed is refused; a record the resolved table lacks is an
     error naming it, and nothing is written;
  7. the build's checksum check: a home block changed to say another value
     than the cache fails the revision's own (exact) client build naming the
     config group, and `unpack --organized` names the block's file:line;
  8. a record stated in two listed files is refused by the pack and by
     organize, naming both files and lines; a `[sources] client_keys` line
     (the retired list of server sections' client keys) and an except() on a
     pack line (the retired way to state a record twice) are refused.

    python3 tools/test_organize.py --cachepack 3rd/rscache/tools/cachepack/cachepack
"""

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FAILS = []
REV = "osrs243"
TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param", "seq", "spotanim",
         "varbit", "varp", "varc", "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable")


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


def run(cmd, what, want_rc=0):
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = proc.stdout.decode("latin-1")
    if (proc.returncode == 0) != (want_rc == 0):
        print(out[-3000:])
    check((proc.returncode == 0) == (want_rc == 0), "%s (exit %d)" % (what, proc.returncode))
    return out


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(text.encode("latin-1"))


def read(path):
    with open(path, "rb") as f:
        return f.read().decode("latin-1")


def snapshot(root):
    out = {}
    for base, _dirs, names in os.walk(root):
        for name in names:
            p = os.path.join(base, name)
            out[os.path.relpath(p, root).replace(os.sep, "/")] = hashlib.sha1(open(p, "rb").read()).hexdigest()
    return out


def groups(cache):
    """{(index, group): sha1 of the stored container} of a dat2 folder."""
    out = {}
    with open(os.path.join(cache, "main_file_cache.dat2"), "rb") as dat:
        data = dat.read()
    for name in os.listdir(cache):
        if not name.startswith("main_file_cache.idx"):
            continue
        index = int(name[len("main_file_cache.idx"):])
        idx = open(os.path.join(cache, name), "rb").read()
        for g in range(len(idx) // 6):
            e = idx[g * 6:g * 6 + 6]
            size = (e[0] << 16) | (e[1] << 8) | e[2]
            sector = (e[3] << 16) | (e[4] << 8) | e[5]
            if sector == 0:
                continue
            body = bytearray()
            head = 10 if g > 0xFFFF else 8
            while len(body) < size:
                block = data[sector * 520:sector * 520 + 520]
                take = min(size - len(body), 520 - head)
                body += block[head:head + take]
                sector = int.from_bytes(block[6:9] if head == 10 else block[4:7], "big")
            out[(index, g)] = hashlib.sha1(bytes(body)).hexdigest()
    return out


EXPORT_HEADER = "// Unpacked by cachepack from a inv cache.\n\n"


def inv_block(name, size, server=None):
    s = server or {}
    lines = ["[%s]" % name, "size=%s" % size, "param=default"]
    for k in ("scope", "restock", "allstock", "stackall", "stock"):
        lines.append("%s=%s" % (k, s.get(k, "default")))
    return "\n".join(lines) + "\n\n"


TABLE = "scope=temp\nrestock=no\nallstock=no\nstackall=no\nstock=empty\n"


def tree(root):
    """The content tree: the revision's export, its record files, the lists;
    a world over it."""
    write(os.path.join(root, "meta.ini"), "[cache]\ngame = 1\nepoch = 2\nrevision = 243\nquirks = 0\n"
                                          "rev_name = %s\n\n[worlds]\nlist = %s fxw\n" % (REV, REV))
    with open(os.path.join(HERE, "test_organize_fields_inv.ini"), encoding="utf-8") as f:
        write(os.path.join(root, "fields", "inv.ini"), f.read())
    names = ["fx_shop", "fx_bag", "fx_absent"]
    table = dict(l.split("=", 1) for l in TABLE.splitlines())
    write(os.path.join(root, "configs", REV, "all.inv"), EXPORT_HEADER +
          "[fx_shop]\nsize=10\nparam=default\nscope=shared\nrestock=yes\nallstock=no\nstackall=no\n"
          "stock1=fx_bread,5,100\n\n" + inv_block("fx_bag", 28, table) + inv_block("fx_absent", 5))
    # Each world's id table restates every name it packs: the cache's pinned,
    # the server-only ones bare (a record no line names is refused).
    for world, bare in ((REV, ["fx_server_only"]), ("fxw", ["fx_server_only", "fx_world_bag"])):
        write(os.path.join(root, "pack", world, "inv.pack"),
              "".join("%d=%s\n" % (i, n) for i, n in enumerate(names)) +
              "".join("%s\n" % n for n in bare))
    s = "server/scripts/%s/" % REV
    # a server-only record, whole, with comments
    write(os.path.join(root, s + "areas/area_town/configs/town.inv"),
          "// The town's shops.\n\n"
          "// The general store's stockroom.\n"
          "[fx_server_only]\n"
          "size=3\n"
          "param=default\n"
          "// It never restocks.\n"
          "scope=perm\n"
          "restock=no // the stockroom waits\n"
          "allstock=yes\n"
          "stackall=no\n"
          "stock=empty\n"
          "// end of the stockroom\n\n")
    write(os.path.join(root, "pack", REV, "inv.serverfields"), TABLE)
    lists = {"inv": ["configs/%s/all.inv" % REV, s + "areas/area_town/configs/town.inv"]}
    for world in (REV, "fxw"):
        d = os.path.join(root, "pack", world)
        extra = ["server/scripts/fxw/fxw.inv"] if world == "fxw" else []
        for t in TYPES:
            write(os.path.join(d, "%s.packsources" % t),
                  "// The .%s record files the %s world builds.\n" % (t, world) +
                  "".join(p + "\n" for p in sorted(lists.get(t, []) + (extra if t == "inv" else []))))
        write(os.path.join(d, "script.packsources"), "// scripts\n")
        write(os.path.join(d, "spawn.packsources"), "// spawns\n")
        for half in ("client", "server"):
            write(os.path.join(d, "2_configs.%s.pack" % half),
                  "5 = inv @ inv.pack\n")
        write(os.path.join(d, "pack_revconfig_%s.ini" % world),
              "[pack]\nrevision = 243\nepoch = dat2\n\n[ids]\nwide = none\n\n"
              "[sources]\ncontent = ../..\nrev = %s\n%s\n"
              "[dat2_pack:client]\nmaster_index = 255\n2 = 2_configs.client.pack\n\n"
              "[dat2_pack:server]\nmaster_index = 255\n2 = 2_configs.server.pack\n"
              % (REV, "\n[statements]\n2_configs.groups = {0}2_configs.groups\n"
                 "client.crcs = {0}client.crcs\n".format("" if world == REV else "../%s/" % REV)))
    write(os.path.join(root, "server/scripts/fxw/fxw.inv"), "// The world's own bag.\n\n"
                                                         "[fx_world_bag]\nsize=4\nparam=default\n"
                                                         "scope=perm\nrestock=no\nallstock=no\n"
                                                         "stackall=yes\nstock=empty\n\n")


def mapping(root):
    m = os.path.join(root, "mapping")
    head = "type\tid\tname\thome_folder\thome_file\tconfidence\treason\n"
    write(os.path.join(m, "rules.tsv"), "type\tid\tname\trule\thome_folder\thome_file\n"
                                        "inv\t0\tfx_shop\tfollows_owner\tareas/area_town\tconfigs/town.inv\n"
                                        "inv\t2\tfx_absent\tfollows_owner\tareas/area_town\tconfigs/town.inv\n")
    write(os.path.join(m, "answers", "0000.tsv"), head + "inv\t1\tfx_bag\tstay\t-\tlow\tr\n")
    for f in ("overrides.tsv", "overrides2.tsv", "overrides3.tsv"):
        write(os.path.join(m, "reconcile", f), "type\tid\tname\told_home_folder\tnew_home_folder\t"
                                               "new_home_file\twhy\n")
    write(os.path.join(m, "reconcile", "area_spellings.tsv"), "spelling_used\tcanonical_folder\tn\tnote\n")
    write(os.path.join(m, "answers", "_folders.tsv"), "folder\torigin\twhat\n")
    return m


def pack(cp, root, world, cache, out, want_rc=0, what=None):
    """The world's client from nothing (--exact: the revision's statements;
    for the revision itself, its checksum check), its server over the base."""
    os.makedirs(out, exist_ok=True)
    text = ""
    for half in ("client", "server"):
        d = os.path.join(out, half)
        shutil.rmtree(d, ignore_errors=True)
        # Forward slashes: the revision's statements are found beside the
        # revconfig by its last `/`.
        text += run([cp, "pack", "--revconfig",
                     os.path.join(root, "pack", world, "pack_revconfig_%s.ini" % world).replace(os.sep, "/"),
                     "--output", half, "--out", d] + (["--exact"] if half == "client" else ["--base", cache]),
                    what or "pack %s's %s" % (world, half), want_rc if half == "client" else 0)
        if want_rc:
            return text
    return {h: groups(os.path.join(out, h)) for h in ("client", "server")}


# Every config type's list (cachepack list): a tree is packed from exactly
# the files its revision's lists name (cp_walk_content), so a fixture names
# its export in its own type's list and leaves the others empty.
LIST_TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param", "seq", "spotanim",
              "varbit", "varp", "varc", "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable")


def write_lists(tree, rev, types):
    """pack/<rev>/<type>.packsources for every type and script.packsources:
    `types` name configs/<rev>/all.<type>, the rest nothing."""
    for t in LIST_TYPES + ("script",):
        write(os.path.join(tree, "pack", rev, "%s.packsources" % t),
              "configs/%s/all.%s\n" % (rev, t) if t in types else "// nothing\n")


def organize(cp, root, world, resolved, report, missed="keep", want_rc=0, what=None, allow_unpack=True):
    args = [cp, "organize", os.path.join(root, "pack", world, "pack_revconfig_%s.ini" % world).replace(os.sep, "/"),
            "--resolved", resolved, "--report", report]
    if allow_unpack:
        args.append("--allow-unpack")
    if missed:
        args.append("--missed=" + missed)
    return run(args, what or "organize %s (--missed=%s)" % (world, missed), want_rc)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cachepack", required=True)
    ap.add_argument("--keep", action="store_true")
    args = ap.parse_args()
    cp = os.path.abspath(args.cachepack)
    work = tempfile.mkdtemp(prefix="organize_")
    try:
        root = os.path.join(work, "content")
        tree(root)
        # The base cache: the export's records packed from text.
        src = os.path.join(work, "src")
        write(os.path.join(src, "meta.ini"), read(os.path.join(root, "meta.ini")))
        write(os.path.join(src, "configs", REV, "all.inv"), read(os.path.join(root, "configs", REV, "all.inv")))
        write(os.path.join(src, "pack", REV, "inv.pack"), read(os.path.join(root, "pack", REV, "inv.pack")))
        write_lists(src, REV, ("inv",))
        src_revconfig = os.path.join(src, "pack", REV, "pack_revconfig_%s.ini" % REV)
        write(src_revconfig, "[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n" % REV)
        cache = os.path.join(work, "cache")
        run([cp, "pack", "--revconfig", src_revconfig, "--out", cache, "--types", "inv"],
            "pack the base cache")
        # The revision's statements of how its cache stores its groups (an
        # exact build re-states them): what the old export writes.
        old = os.path.join(work, "old_export")
        run([cp, "unpack", "--cache", cache, "--rev", REV, "--src", old, "--types", "inv"],
            "state the base cache's groups")
        write(os.path.join(root, "pack", REV, "2_configs.groups"),
              read(os.path.join(old, "pack", REV, "2_configs.groups")))
        lists = [os.path.join(root, "pack", REV, "%s.packsources" % t) for t in TYPES]
        before = {w: pack(cp, root, w, cache, os.path.join(work, "before", w)) for w in (REV, "fxw")}

        resolved = os.path.join(work, "resolved.tsv")
        out = run([sys.executable, os.path.join(HERE, "organize_apply.py"), "resolve", "--content", root,
                   "--rev", REV, "--mapping", mapping(work), "--out", resolved], "resolve the mapping")

        # 6a. no --missed: refused, nothing written
        snap = snapshot(root)
        out = organize(cp, root, REV, resolved, os.path.join(work, "r0"), missed=None, want_rc=1,
                       what="organize without --missed is refused")
        check("--missed=standard" in out and snapshot(root) == snap, "  ... saying both choices, writing nothing")
        # 6b. a record the table lacks: an error naming it, nothing written
        short = os.path.join(work, "short.tsv")
        write(short, "".join(l for l in read(resolved).splitlines(True) if "\tfx_absent\t" not in l))
        out = organize(cp, root, REV, short, os.path.join(work, "r1"), want_rc=1,
                       what="a record the resolved table lacks fails the run")
        check("inv [fx_absent]: not in the resolved table" in out and snapshot(root) == snap,
              "  ... naming it, and nothing in the tree moved")
        # 6c. --missed=standard (a dry run): the table's values for the missed record
        dry = os.path.join(work, "dry")
        run([cp, "organize", os.path.join(root, "pack", REV, "pack_revconfig_%s.ini" % REV).replace(os.sep, "/"),
             "--resolved",
             resolved, "--missed=standard", "--dry-run", dry, "--allow-unpack"], "a --missed=standard dry run")
        town = read(os.path.join(dry, "tree", "server/scripts/%s/areas/area_town/configs/town.inv" % REV))
        check("[fx_absent]\nsize=5\nparam=default\nscope=temp\nrestock=no\nallstock=no\nstackall=no\n"
              "stock=empty\n" in town, "  standard: the missed record states the table's values")
        check("inv\tfx_absent\t" in read(os.path.join(dry, "organize.missed.tsv")), "  ... and is listed")
        check(snapshot(root) == snap, "  ... and the dry run touched nothing in the tree")
        # 6c'. a home file the tree does not have yet: written with a one-line
        # header naming its folder (cp_layout_home_folder)
        market = "server/scripts/%s/areas/area_market/configs/market.inv" % REV
        moved_table = os.path.join(work, "market.tsv")
        write(moved_table, "".join(
            "\t".join(l.split("\t")[:3] + [market] + l.split("\t")[4:]) if "\tfx_absent\t" in l else l
            for l in read(resolved).splitlines(True)))
        dry = os.path.join(work, "dry_market")
        run([cp, "organize", os.path.join(root, "pack", REV, "pack_revconfig_%s.ini" % REV).replace(os.sep, "/"),
             "--resolved", moved_table, "--missed=standard", "--dry-run", dry, "--allow-unpack"],
            "a dry run with a new home file")
        new = read(os.path.join(dry, "tree", market))
        check(new.startswith("// The inv records of areas/area_market (%s).\n\n[fx_absent]\n" % REV),
              "  a new home file: its header names its folder, then the record")
        # 6d. --missed=effective: the values tools/organize_apply.py effective
        # gives (here by hand, other than the table's), never the table's; a
        # missed field it gives no value is an error; the switch needs the file.
        eff = os.path.join(work, "effective.tsv")
        write(eff, "type\tname\tfield\tline\twhy\n" + "".join(
            "inv\tfx_absent\t%s\t%s=%s\ttest\n" % (k, k, v) for k, v in
            (("scope", "perm"), ("restock", "no"), ("allstock", "yes"), ("stackall", "no"), ("stock", "empty"))))
        dry = os.path.join(work, "dry_eff")
        run([cp, "organize", os.path.join(root, "pack", REV, "pack_revconfig_%s.ini" % REV).replace(os.sep, "/"),
             "--resolved", resolved, "--missed=effective", "--effective", eff, "--dry-run", dry, "--allow-unpack"],
            "a --missed=effective dry run")
        town = read(os.path.join(dry, "tree", "server/scripts/%s/areas/area_town/configs/town.inv" % REV))
        check("[fx_absent]\nsize=5\nparam=default\nscope=perm\nrestock=no\nallstock=yes\nstackall=no\n"
              "stock=empty\n" in town, "  effective: the missed record states the effective values")
        check("\teffective\t" in read(os.path.join(dry, "organize.missed.tsv")), "  ... and is listed")
        write(eff, "".join(l for l in read(eff).splitlines(True) if "\tstock\t" not in l))
        out = run([cp, "organize", os.path.join(root, "pack", REV, "pack_revconfig_%s.ini" % REV).replace(os.sep, "/"),
                   "--resolved", resolved, "--missed=effective", "--effective", eff, "--dry-run",
                   os.path.join(work, "dry_eff2"), "--allow-unpack"], "a missed field with no effective value fails", 1)
        check("inv [fx_absent]: --missed=effective: no effective value for stock" in out, "  ... naming it")
        out = run([cp, "organize", os.path.join(root, "pack", REV, "pack_revconfig_%s.ini" % REV).replace(os.sep, "/"),
                   "--resolved", resolved, "--missed=effective", "--dry-run", os.path.join(work, "dry_eff3")],
                  "--missed=effective without --effective is refused", 1)
        check("go together" in out and snapshot(root) == snap, "  ... and nothing in the tree moved")

        # 6e. a record whose home is `_unpack`, without --allow-unpack: an error
        # naming it (the dump is the cache's raw dump, which git does not keep)
        out = organize(cp, root, REV, resolved, os.path.join(work, "r1b"), allow_unpack=False, want_rc=1,
                       what="a record resolved to _unpack fails the run without --allow-unpack")
        check("resolved to _unpack: the dump is the cache's raw dump, which git does not keep" in out and
              snapshot(root) == snap, "  ... naming it, and nothing in the tree moved")

        # The real run, both worlds, --missed=keep.
        organize(cp, root, REV, resolved, os.path.join(work, "r2"))
        organize(cp, root, "fxw", resolved, os.path.join(work, "r3"))
        s = os.path.join(root, "server", "scripts", REV)
        dump_by_organize = read(os.path.join(s, "_unpack", "all.inv"))
        # The revision's cache as the exact build states it (the text-packed
        # base stores its containers otherwise; Jagex's cache is what an exact
        # build reproduces, and so is this).
        exact_cache = os.path.join(work, "before", REV, "client")
        run([cp, "unpack", REV, exact_cache, "--src", root] + sum((["--organized", l] for l in lists), []),
            "unpack --organized after organize")
        check(read(os.path.join(s, "_unpack", "all.inv")) == dump_by_organize,
              "2. the regenerated dump is byte for byte organize's")
        check(os.path.isfile(os.path.join(root, "pack", REV, "client.crcs")), "   ... and it wrote client.crcs")
        after = {w: pack(cp, root, w, cache, os.path.join(work, "after", w)) for w in (REV, "fxw")}
        for w in (REV, "fxw"):
            for h in ("client", "server"):
                diff = sorted(k for k in set(before[w][h]) | set(after[w][h])
                              if before[w][h].get(k) != after[w][h].get(k))
                check(not diff, "1. %s %s: every group the same (%d groups)%s"
                      % (w, h, len(after[w][h]), "" if not diff else ": differ %s" % diff))

        # 3. what organize wrote
        town = read(os.path.join(s, "areas/area_town/configs/town.inv"))
        print(town)
        check(town.startswith("// The town's shops.\n\n"), "3. the home keeps its file header")
        check("// The general store's stockroom.\n[fx_server_only]\n" in town, "   a lead comment stays above its record")
        check("// It never restocks.\nscope=perm\n" in town, "   a key comment stays above its key")
        check("restock=no // the stockroom waits\n" in town, "   a kept line keeps its trailing comment")
        check("stock=empty\n// end of the stockroom\n\n" in town, "   an end comment stays at the end")
        check("[fx_shop]\nsize=10\nparam=default\n" in town and "\n[fx_absent]\nsize=5\n" in town,
              "   the export's records a rule homes move in whole, the missed one too")
        check("[fx_absent]\nsize=5\nparam=default\nscope=default\n" in town,
              "   keep: the missed record keeps today's lines (absent fields stated `default`)")
        check("[fx_server_only]\nsize=3\nparam=default\n" in town, "   the server-only record keeps its home")
        check(not os.path.exists(os.path.join(root, "configs", REV, "all.inv")), "   the export is gone")
        lst = read(os.path.join(root, "pack", REV, "inv.packsources"))
        check(lst.splitlines()[1:] == ["server/scripts/%s/_unpack/all.inv" % REV,
                                       "server/scripts/%s/areas/area_town/configs/town.inv" % REV],
              "   the revision's list names the dump and the home")
        check("server/scripts/fxw/fxw.inv" in read(os.path.join(root, "pack", "fxw", "inv.packsources")),
              "   the world's list keeps its own file")
        check(read(os.path.join(root, "server/scripts/fxw/fxw.inv")).endswith("stackall=yes\nstock=empty\n\n"),
              "   the world's own file is untouched")
        # 4. every line not written is reported
        rep = read(os.path.join(work, "r2", "organize.lines.tsv"))
        check("all.inv:1\theader of a file organize deletes" in rep, "4. a deleted file's header is reported")
        # 5. idempotent
        snap = snapshot(root)
        organize(cp, root, REV, resolved, os.path.join(work, "r4"), what="organize again")
        organize(cp, root, "fxw", resolved, os.path.join(work, "r5"), what="organize the world again")
        check(snapshot(root) == snap, "5. a second run changes nothing")
        # 7. the checks a changed home block fails
        bad = town.replace("[fx_shop]\nsize=10\n", "[fx_shop]\nsize=11\n")
        write(os.path.join(s, "areas/area_town/configs/town.inv"), bad)
        out = pack(cp, root, REV, cache, os.path.join(work, "bad"), want_rc=1,
                   what="7. the revision's own build fails on a home block that is not the cache's")
        check("client config group 5 (inv) is not the cache's" in out, "   ... naming the config group")
        out = run([cp, "unpack", REV, exact_cache, "--src", root] + sum((["--organized", l] for l in lists), []),
                  "unpack --organized holds a changed home block to the cache", want_rc=1)
        check("town.inv:" in out and "inv [fx_shop] size=11: the cache states 10" in out,
              "   ... naming its file:line and the cache's value")
        write(os.path.join(s, "areas/area_town/configs/town.inv"), town)
        # 8. one record, one statement: a second block of a listed name is
        # refused by the pack and by organize, naming both places
        twice = "server/scripts/%s/shop/configs/shops.inv" % REV
        write(os.path.join(root, twice), "// A second statement of the general store.\n\n"
                                         "[fx_shop]\nsize=10\nparam=default\nscope=shared\nrestock=yes\n"
                                         "allstock=no\nstackall=no\nstock=empty\n\n")
        lst_path = os.path.join(root, "pack", REV, "inv.packsources")
        listed = read(lst_path)
        write(lst_path, listed + twice + "\n")
        out = pack(cp, root, REV, cache, os.path.join(work, "twice"), want_rc=1,
                   what="8. a record stated in two listed files fails the pack")
        check("shops.inv:3: [fx_shop] is stated twice:" in out and "town.inv:" in out,
              "   ... naming both files and lines")
        snap = snapshot(root)
        out = organize(cp, root, REV, resolved, os.path.join(work, "r6"), want_rc=1,
                       what="   organize refuses it too")
        check("is stated twice" in out and snapshot(root) == snap, "   ... and moves nothing")
        write(lst_path, listed)
        os.remove(os.path.join(root, twice))
        ini = os.path.join(root, "pack", REV, "pack_revconfig_%s.ini" % REV)
        ini_text = read(ini)
        write(ini, ini_text.replace("[sources]\n", "[sources]\nclient_keys = ../%s/server_client_keys.txt\n" % REV))
        out = pack(cp, root, REV, cache, os.path.join(work, "ckeys"), want_rc=1,
                   what="   a `[sources] client_keys` line fails the pack")
        check("[sources] client_keys is gone" in out, "   ... saying it is gone")
        write(ini, ini_text.replace("[sources]\n", "[sources]\nconfigs = configs/%s server/scripts/%s\n" % (REV, REV)))
        out = pack(cp, root, REV, cache, os.path.join(work, "croots"), want_rc=1,
                   what="   a `[sources] configs` line fails the pack")
        check("[sources] configs is gone" in out, "   ... saying it is gone")
        write(ini, ini_text)
        # and an except() on a pack line (it took a name out of a table so a
        # later table could state that record again)
        cfg = os.path.join(root, "pack", REV, "2_configs.client.pack")
        cfg_text = read(cfg)
        write(cfg, cfg_text.replace("inv @ inv.pack", 'inv @ inv.pack except("fx_bag")'))
        out = pack(cp, root, REV, cache, os.path.join(work, "except"), want_rc=1,
                   what="   an except() on a pack line fails the pack")
        check("except() is gone" in out and "2_configs.client.pack:1" in out, "   ... at its file:line")
        write(cfg, cfg_text)
    finally:
        if args.keep:
            print("kept " + work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("%d check(s) failed" % len(FAILS) if FAILS else "all checks passed")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
