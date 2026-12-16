#!/usr/bin/env python3
"""The `_unpack` process (docs/UNPACK.md): `cachepack unpack <rev> <cache> [<previous>]`.

Two tiny caches are packed here from text (no Jagex cache is read), and the
dump is held to its form and its three proofs:

  1. a full dump states every key of the type, in the agreed form (blocks
     only, the cache's values, `key=default` where it states nothing, LF, id
     order: the export's block without its header), the server fields from the
     revision's table (`pack/<rev>/<type>.serverfields`) when it has one, and a
     second run writes the same bytes;
  2. a cache whose records are all unchanged, unpacked against the previous
     one, writes nothing: no new records, no `.merge`, no `.removed` (a cache
     against ITSELF is refused outright: nothing could be learned from it);
  3. a cache with one record added and one changed, unpacked against the
     previous one, gives exactly that record in `all.npc`, exactly that change
     in `all.npc.merge` (new block, old block), and the new id's placeholder
     name in the revision's id table, which starts from the previous one's.

Plus: a record the cache dropped is listed in `.removed` by its old name;
`--organized` leaves out what a packsources' files already state (deleting a
dump that has nothing left); and the three refusals, each before anything is
written: (a) the previous cache is the same cache, (b) the folder's dump was
made from something else (`.unpacked`; `--redump` overrides), (c) the
revision's packsources homes records elsewhere and no `--organized` was given.

    python3 tools/test_unpack_dump.py --cachepack 3rd/rscache/tools/cachepack/cachepack
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout as layout  # noqa: E402

FAILS = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        FAILS.append(what)


def run(cp, args, what):
    proc = subprocess.run([cp] + args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = proc.stdout.decode("latin-1")
    if proc.returncode != 0:
        print(out)
    check(proc.returncode == 0, what + " (exit %d)" % proc.returncode)
    return out


def keys_of(cp, rev):
    out = subprocess.check_output([cp, "keys", "--rev", rev, "--types", "npc"]).decode()
    return [line.split()[1:3] for line in out.splitlines() if line.startswith("npc ")]


def block(keys, name, stated):
    """A full export block (every key, `key=default` where unstated): what
    `pack` reads."""
    out = ["[%s]" % name]
    for key, kind in keys:
        if key in stated:
            out.append("%s=%s" % (key, stated[key]))
        elif kind == "indexed" and key + "1" in stated:
            out.append("%s1=%s" % (key, stated[key + "1"]))
        else:
            out.append(key + "=default")
    return "\n".join(out) + "\n\n"


def dump_block(keys, name, stated, table=()):
    """The dump's form of a record (docs/UNPACK.md): the export's block, a
    table's params (`server_param`, the server's) after the record's params
    (a `param=default` marker stays: the client gets none) and its other
    fields at the end, in the unpack's reading order (cp_unpack.c reorder:
    name/desc, then model/shape/head, then recol/retex, then the rest as they
    came)."""
    lines = block(keys, name, stated).rstrip("\n").split("\n")[1:]
    params = [l for l in table if l.startswith("server_param=")]
    if params:
        at = max(i for i, l in enumerate(lines) if l.startswith("param="))
        lines[at + 1:at + 1] = params
    lines += [l for l in table if not l.startswith("server_param=")]

    def rank(l):
        if l.startswith(("name=", "desc=")):
            return 0
        if l.startswith(("model", "shape", "head")):
            return 1
        if l.startswith(("recol", "retex")):
            return 2
        return 3
    lines = sorted(lines, key=rank)
    return "[%s]\n" % name + "\n".join(lines) + "\n\n"


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(text.encode("latin-1"))


def read(path):
    with open(path, "rb") as f:
        return f.read().decode("latin-1")


def meta(rev, number):
    return ("[cache]\ngame = 1\nepoch = 2\nrevision = %d\nquirks = 0\nrev_name = %s\n"
            % (number, rev))


def pack_cache(cp, work, rev, number, records, table, out, inv=False):
    """A cache holding `records` (name -> stated keys) at the ids of `table`,
    and with `inv`, one inv record too (another cache, the same npcs)."""
    tree = os.path.join(work, "tree_" + rev)
    shutil.rmtree(tree, ignore_errors=True)
    keys = keys_of(cp, rev)
    write(os.path.join(tree, "meta.ini"), meta(rev, number))
    write(os.path.join(tree, layout.home("fixture", rev, "all.npc")),
          "".join(block(keys, n, records[n]) for n in records))
    write(os.path.join(tree, "pack", rev, "npc.pack"), table)
    types = "npc"
    if inv:
        write(os.path.join(tree, layout.home("fixture", rev, "all.inv")), "[pu_inv]\nsize=5\nparam=default\n\n")
        write(os.path.join(tree, "pack", rev, "inv.pack"), "0=pu_inv\n")
        types = "npc,inv"
    write_lists(tree, rev, types.split(","))
    run(cp, ["pack", "--revconfig", os.path.join(tree, "pack", rev, "pack_revconfig_%s.ini" % rev),
             "--out", out, "--types", types],
        "pack the %s test cache%s" % (rev, " (with an inv)" if inv else ""))


# Every config type's list (cachepack list): a tree is packed from exactly
# the files its revision's lists name (cp_walk_content), so a fixture names
# its export in its own type's list and leaves the others empty.
LIST_TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param", "seq", "spotanim",
              "varbit", "varp", "varc", "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable")


def prev_revconfig(root, rev):
    """The pack revconfig of the world a new revision is introduced over
    (`unpack --previous-revconfig`): written when the root has none; its
    folder holds the world's id tables."""
    path = os.path.join(root, "pack", rev, "pack_revconfig_%s.ini" % rev)
    if not os.path.exists(path):
        write(path, "[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n" % rev)
    return path


def write_lists(tree, rev, types):
    """pack/<rev>/<type>.packsources for every type and script.packsources:
    `types` name the fixture's all.<type> (scripts/fixture/<rev>/), the rest nothing."""
    for t in LIST_TYPES + ("script",):
        write(os.path.join(tree, "pack", rev, "%s.packsources" % t),
              layout.home("fixture", rev, "all.%s" % t) + "\n" if t in types else "// nothing\n")
    # The world's pack revconfig, which a tree command is given: it reads no
    # statement.
    write(os.path.join(tree, "pack", rev, "pack_revconfig_%s.ini" % rev),
          "[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n" % rev)


def snapshot(root):
    files = {}
    for base, _dirs, names in os.walk(root):
        for name in names:
            path = os.path.join(base, name)
            files[os.path.relpath(path, root).replace(os.sep, "/")] = open(path, "rb").read()
    return files


def unpack_files(root, rev):
    """The dump files of a revision's _unpack (not its `.unpacked` marker)."""
    d = os.path.join(root, layout.unpack_dir(rev))
    return sorted(n for n in os.listdir(d) if not n.startswith(".")) if os.path.isdir(d) else []


def refused(cp, args, root, what):
    """`args` must fail with one `refused:` sentence and change nothing under `root`."""
    before = snapshot(root)
    proc = subprocess.run([cp] + args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    out = proc.stdout.decode("latin-1")
    lines = [l for l in out.splitlines() if "refused:" in l]
    check(proc.returncode != 0 and len(lines) == 1, "refused: " + what)
    if lines:
        print("     " + lines[0])
    check(snapshot(root) == before, "  ... and nothing was written or deleted")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cachepack", required=True)
    ap.add_argument("--keep", action="store_true", help="leave the scratch folder")
    args = ap.parse_args()
    cp = os.path.abspath(args.cachepack)

    work = tempfile.mkdtemp(prefix="unpack_dump_")
    try:
        alpha = {"name": "Alpha", "op1": "Talk-to", "model1": "100", "size": "1"}
        beta = {"name": "Beta", "vislevel": "12", "model1": "101"}
        alpha2 = dict(alpha, op1="Trade")
        gamma = {"name": "Gamma", "model1": "102", "op2": "Attack"}
        prev_cache = os.path.join(work, "cache_prev")
        new_cache = os.path.join(work, "cache_new")
        pack_cache(cp, work, "osrs242", 242, {"pu_a": alpha, "pu_b": beta},
                   "0=pu_a\n1=pu_b\n", prev_cache)
        pack_cache(cp, work, "osrs243", 243, {"pu_a": alpha2, "pu_b": beta, "pu_c": gamma},
                   "0=pu_a\n1=pu_b\n2=pu_c\n", new_cache)

        # The content root the unpack writes into: osrs242's id table only.
        root = os.path.join(work, "root")
        table_242 = "0=pu_a\n1=pu_b\n"
        write(os.path.join(root, "meta.ini"), meta("osrs242", 242))
        write(os.path.join(root, "pack", "osrs242", "npc.pack"), table_242)
        pristine = os.path.join(work, "pristine")
        shutil.copytree(root, pristine)

        # ---- 1. the full dump: its form, and twice = identical
        run(cp, ["unpack", "osrs242", prev_cache, "--src", root], "full dump of osrs242")
        dump = os.path.join(root, layout.unpack_dir("osrs242"), "all.npc")
        keys = keys_of(cp, "osrs242")
        A = {"name": "Alpha", "model1": "100", "size": "1", "op1": "Talk-to"}
        B = {"name": "Beta", "model1": "101", "vislevel": "12"}
        want = dump_block(keys, "pu_a", A) + dump_block(keys, "pu_b", B)
        got = read(dump) if os.path.exists(dump) else ""
        check(got == want, "the dump states exactly the cache's keys, blocks only, LF, id order")
        if got != want:
            print("got:\n" + got)
        check("\r" not in got and not got.startswith("//"), "no CR, no header")
        check(unpack_files(root, "osrs242") == ["all.npc"], "a full dump writes all.npc alone")
        check(read(os.path.join(root, "pack", "osrs242", "npc.pack")) == table_242,
              "a table that names every id is not rewritten")
        origin = os.path.join(root, "pack", "osrs242", "unpack.origin")
        check(os.path.isfile(origin) and read(origin) ==
              read(os.path.join(root, layout.unpack_dir("osrs242"), ".unpacked")),
              "what the dump was made from is also in pack/<rev>/unpack.origin (git keeps it; not the dump)")
        first = snapshot(root)
        run(cp, ["unpack", "osrs242", prev_cache, "--src", root], "full dump again")
        check(snapshot(root) == first, "unpacking twice writes identical files")

        # ---- 1b. the revision's server-field table: every block states its lines
        t_root = os.path.join(work, "table")
        shutil.copytree(pristine, t_root)
        write(os.path.join(t_root, "pack", "osrs242", "npc.serverfields"),
              "// the table\nhitpoints=10\nserver_param=attackrate,4\n")
        run(cp, ["unpack", "osrs242", prev_cache, "--src", t_root], "full dump with a table")
        t_got = read(os.path.join(t_root, layout.unpack_dir("osrs242"), "all.npc"))
        table = ("server_param=attackrate,4", "hitpoints=10")
        t_want = dump_block(keys, "pu_a", A, table) + dump_block(keys, "pu_b", B, table)
        check(t_got == t_want, "a table's params join the param map, its other fields end the block")
        if t_got != t_want:
            print("got:\n" + t_got)

        # ---- 2. unchanged records: nothing new, no merge file; itself: refused
        same_cache = os.path.join(work, "cache_same")
        pack_cache(cp, work, "osrs243", 243, {"pu_a": alpha, "pu_b": beta},
                   "0=pu_a\n1=pu_b\n", same_cache, inv=True)
        self_root = os.path.join(work, "self")
        shutil.copytree(pristine, self_root)
        out = run(cp, ["unpack", "osrs243", same_cache, prev_cache, "--types", "npc",
                       "--previous-revconfig", prev_revconfig(self_root, "osrs242"),
                       "--src", self_root], "osrs243 (the same npcs) against osrs242")
        check(unpack_files(self_root, "osrs243") == [],
              "unchanged records: no all.npc, no .merge, no .removed")
        check("0 new, 0 changed, 0 removed" in out, "unchanged records: the counts say nothing")
        refused(cp, ["unpack", "osrs242", prev_cache, prev_cache, "--previous-revconfig", prev_revconfig(self_root, "osrs242"), "--src", self_root], self_root,
                "(a) a cache against itself")
        copy_cache = os.path.join(work, "cache_prev_copy")
        shutil.copytree(prev_cache, copy_cache)
        refused(cp, ["unpack", "osrs242", prev_cache, copy_cache, "--previous-revconfig", prev_revconfig(self_root, "osrs242"), "--redump", "--src", self_root],
                self_root, "(a) a cache against a copy of itself, even with --redump")

        # ---- 3. one added, one changed
        cmp_root = os.path.join(work, "cmp")
        shutil.copytree(pristine, cmp_root)
        run(cp, ["unpack", "osrs243", new_cache, prev_cache, "--previous-revconfig", prev_revconfig(cmp_root, "osrs242"), "--src", cmp_root],
            "osrs243 against osrs242 (the tree's revision)")
        d = os.path.join(cmp_root, layout.unpack_dir("osrs243"))
        check(unpack_files(cmp_root, "osrs243") == ["all.npc", "all.npc.merge"],
              "the new revision's _unpack holds all.npc and all.npc.merge only")
        new_text = read(os.path.join(d, "all.npc")) if os.path.exists(os.path.join(d, "all.npc")) else ""
        check(new_text == dump_block(keys, "npc_2", {"name": "Gamma", "model1": "102", "op2": "Attack"}),
              "all.npc is exactly the added record, under its placeholder name")
        merge_path = os.path.join(d, "all.npc.merge")
        merge = read(merge_path) if os.path.exists(merge_path) else ""
        check(merge == ("// --------\n" + dump_block(keys, "pu_a", dict(A, op1="Trade")) +
                        dump_block(keys, "pu_a", A)),
              ".merge is exactly the changed record: new block, then old block")
        table_243 = os.path.join(cmp_root, "pack", "osrs243", "npc.pack")
        lines = [l for l in read(table_243).splitlines() if l and not l.startswith("//")] \
            if os.path.exists(table_243) else []
        check(lines == ["0=pu_a", "1=pu_b", "2=npc_2"],
              "the new revision's table: the previous names carried, the new id's placeholder added")
        check(read(os.path.join(cmp_root, "pack", "osrs242", "npc.pack")) == table_242,
              "the previous revision's table is untouched")
        before = snapshot(cmp_root)
        run(cp, ["unpack", "osrs243", new_cache, prev_cache, "--previous-revconfig", prev_revconfig(cmp_root, "osrs242"), "--src", cmp_root], "the comparison again")
        check(snapshot(cmp_root) == before, "the comparison run twice writes identical files")
        refused(cp, ["unpack", "osrs243", new_cache, "--src", cmp_root], cmp_root,
                "(b) a full dump into a folder a comparison made")
        refused(cp, ["unpack", "osrs243", new_cache, same_cache, "--previous-revconfig", prev_revconfig(cmp_root, "osrs243"),
                     "--src", cmp_root], cmp_root,
                "(b) a comparison against another previous revision")

        # ---- removed: the previous cache had a record this one has not
        run(cp, ["unpack", "osrs242", prev_cache, new_cache, "--previous-revconfig", prev_revconfig(cmp_root, "osrs243"),
                 "--src", cmp_root], "osrs242 against osrs243 (a record removed)")
        d2 = os.path.join(cmp_root, layout.unpack_dir("osrs242"))
        check(unpack_files(cmp_root, "osrs242") == ["all.npc.merge", "all.npc.removed"],
              "a removal: .removed and .merge, no all.npc")
        removed = os.path.join(d2, "all.npc.removed")
        check(os.path.exists(removed) and read(removed) == "2=npc_2\n",
              ".removed names the dropped id by the previous revision's name")
        check(read(os.path.join(cmp_root, "pack", "osrs242", "npc.pack")) == table_242,
              "no name is written for an id the cache does not hold")

        # ---- (b) a comparison into a full dump: by its marker, and with none
        b_root = os.path.join(work, "b")
        shutil.copytree(root, b_root)
        refused(cp, ["unpack", "osrs242", prev_cache, new_cache, "--previous-revconfig", prev_revconfig(b_root, "osrs243"),
                     "--src", b_root], b_root, "(b) a comparison over a full dump")
        os.remove(os.path.join(b_root, layout.unpack_dir("osrs242"), ".unpacked"))
        refused(cp, ["unpack", "osrs242", prev_cache, new_cache, "--previous-revconfig", prev_revconfig(b_root, "osrs243"),
                     "--src", b_root], b_root, "(b) a comparison over a dump with no .unpacked")
        run(cp, ["unpack", "osrs242", prev_cache, new_cache, "--previous-revconfig", prev_revconfig(b_root, "osrs243"),
                 "--redump", "--src", b_root], "--redump replaces it on purpose")
        check(unpack_files(b_root, "osrs242") == ["all.npc.merge", "all.npc.removed"],
              "--redump: the folder holds the comparison alone")

        # ---- --organized: records a packsources' files state are left out
        org_root = os.path.join(work, "org")
        shutil.copytree(root, org_root)
        # A home states its record whole (docs/ORGANIZE.md): its client keys
        # are held to the cache's.
        write(os.path.join(org_root, layout.home("area", "osrs242", "pu.npc")),
              block(keys, "pu_b", B))
        sources = os.path.join(org_root, "pack", "osrs242", "npc.packsources")
        write(sources, "// npc records\n%s/all.npc\n%s\n" % (layout.unpack_dir("osrs242"),
                                                          layout.home("area", "osrs242", "pu.npc")))
        refused(cp, ["unpack", "osrs242", prev_cache, "--src", org_root], org_root,
                "(c) the revision homes records elsewhere and no --organized")
        run(cp, ["unpack", "osrs242", prev_cache, "--src", org_root, "--organized", sources],
            "full dump with --organized")
        org_dump = os.path.join(org_root, layout.unpack_dir("osrs242"), "all.npc")
        check(os.path.exists(org_dump) and
              read(org_dump) == dump_block(keys, "pu_a", A),
              "--organized: a record a listed file states is left out")
        write(os.path.join(org_root, layout.home("area", "osrs242", "pu2.npc")),
              block(keys, "pu_a", dict(A, op1="Trade")))
        write(sources, "%s/all.npc\n%s\n%s\n" % (layout.unpack_dir("osrs242"), layout.home("area", "osrs242", "pu.npc"),
                                            layout.home("area", "osrs242", "pu2.npc")))
        proc = subprocess.run([cp, "unpack", "osrs242", prev_cache, "--src", org_root, "--organized", sources],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out = proc.stdout.decode("latin-1")
        check(proc.returncode != 0 and "pu2.npc:" in out and "npc [pu_a] op1=Trade: the cache states Talk-to" in out,
              "--organized: a home's client key that is not the cache's fails, naming its file:line")
        write(os.path.join(org_root, layout.home("area", "osrs242", "pu2.npc")),
              block(keys, "pu_a", A))
        write(sources, "%s/all.npc\n%s\n%s\n" % (layout.unpack_dir("osrs242"), layout.home("area", "osrs242", "pu.npc"),
                                            layout.home("area", "osrs242", "pu2.npc")))
        run(cp, ["unpack", "osrs242", prev_cache, "--src", org_root, "--organized", sources],
            "full dump with every record organized")
        check(not os.path.exists(org_dump), "a dump with nothing left is deleted, not written empty")
        write(sources, layout.home("area", "osrs242", "missing.npc") + "\n")
        proc = subprocess.run([cp, "unpack", "osrs242", prev_cache, "--src", org_root,
                               "--organized", sources], stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT)
        check(proc.returncode != 0, "--organized naming a missing file fails")
    finally:
        if args.keep:
            print("scratch kept: " + work)
        else:
            shutil.rmtree(work, ignore_errors=True)

    print("%d check(s) failed" % len(FAILS) if FAILS else "all checks passed")
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
