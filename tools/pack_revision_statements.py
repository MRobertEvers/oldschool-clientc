#!/usr/bin/env python3
"""State a revision's cache beside its pack revconfig: what `cachepack unpack`
says about the cache that no payload says, and the cache's own gameval groups.

    python3 tools/pack_revision_statements.py --content <tree> --cache <cache dir>
        [--rev osrs243] [--cachepack PATH] [--work DIR] [--check | --apply]

  pack/<rev>/<stem>.groups, 8_sprites.encoding, 12_clientscripts.long.vars,
  5_maps.xteas.json and configs/<rev>/all.<type>.order: the statements an
  exact build (torirspack build --exact) restates the cache's tables and
  groups from (cp_exact.h, cp_order.h).
  gamevals/<rev>/<name>.bin + .memberpack: every group of the cache's gameval
  index (24), its stored bytes and file ids; a pure layout packs index 24
  from these (tools/pack_revconfig_init.py --pure).

--check (the default) prints what differs and exits 1 when anything would
change; --apply writes it. Nothing else of the tree is touched.
"""

import argparse
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import name_ids  # noqa: E402  (tools/name_ids.py)

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DEFAULT_CACHEPACK = os.path.join(REPO, "3rd", "rscache", "tools", "cachepack", "cachepack")
STATEMENT_SUFFIXES = (".groups", ".encoding", ".long.vars", ".xteas.json")


def read_text(path):
    with open(path, "r", encoding="latin-1") as f:
        return f.read()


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
    # The tree's pack files, in the tree's own revision's folder as the tree
    # has them (the copied meta.ini names that revision).
    tree_pack = name_ids.tree_pack(content)
    work_pack = os.path.join(work, "pack", name_ids.tree_rev(content))
    os.makedirs(work_pack)
    for name in os.listdir(tree_pack):
        src = os.path.join(tree_pack, name)
        if os.path.isfile(src) and name.endswith(".pack"):
            shutil.copy2(src, os.path.join(work_pack, name))
    for name in os.listdir(os.path.join(content, "configs")):
        if name.endswith(".compack"):
            shutil.copy2(os.path.join(content, "configs", name),
                         os.path.join(work, "configs", name))


def unpack(cachepack, cache, rev, content, work):
    scratch_tree(content, work)
    cmd = [cachepack, "unpack", "--cache", cache, "--rev", rev, "--src", work, "--assets"]
    run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         universal_newlines=True)
    if run.returncode != 0:
        sys.stderr.write(run.stdout)
        raise SystemExit("pack_revision_statements: cachepack unpack failed (%d)"
                         % run.returncode)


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


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--rev", default="osrs243")
    ap.add_argument("--cachepack", default=DEFAULT_CACHEPACK)
    ap.add_argument("--work", help="scratch directory (kept)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="report only (the default)")
    mode.add_argument("--apply", action="store_true", help="write the files")
    args = ap.parse_args()
    content = os.path.abspath(args.content)
    work = os.path.abspath(args.work) if args.work else tempfile.mkdtemp(prefix="statements_")
    unpack_dir = os.path.join(work, "unpack")
    unpack(args.cachepack, os.path.abspath(args.cache), args.rev, content, unpack_dir)
    count, stale = split_statements(content, unpack_dir, args.rev, args.apply)
    print("statements  %d file(s); %d differ%s" % (count, len(stale),
          (": " + " ".join(stale[:8])) if stale else ""))
    groups, changed = split_gamevals(content, os.path.abspath(args.cache), args.rev, args.apply)
    print("gamevals    %d group(s) of index 24; %d file(s) differ" % (groups, changed))
    if not args.work:
        shutil.rmtree(work, ignore_errors=True)
    if (stale or changed) and not args.apply:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
