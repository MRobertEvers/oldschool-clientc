#!/usr/bin/env python3
"""State a revision's cache in a world built from it: what `cachepack unpack`
says about the cache that no payload says, and the cache's own gameval groups.

    python3 tools/pack_revision_statements.py --content <tree> --cache <cache dir>
        [--rev osrs243] [--world W] [--cachepack PATH] [--work DIR] [--check | --apply]

The world (`--world`, default the revision's own world, pack/<rev>/) says where
each file is; nothing is found by the revision's name:
  <stem>.groups, 8_sprites.encoding, 12_clientscripts.long.vars,
  5_maps.xteas.json and all.<type>.order: the statements an exact build
  (torirspack build --exact) restates the cache's tables and groups from
  (cp_exact.h, cp_order.h), each written to the file the world's revconfig
  `[statements]` line of that name states.
  The gameval index (24): each group's stored bytes to the file its line in
  the world's 24_gamevals.pack names (`file("<folder>/<name>")`,
  gamevals/<folder>/<name>.bin) and its file ids to the `<name>.memberpack`
  the world's revconfig states; a pure layout packs index 24 from these
  (tools/pack_revconfig_init.py --pure).
A statement or group the world does not state is listed, not written (state
it in the world's files first), and the run exits 1.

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
import pack_revconfig_init as init  # noqa: E402  (tools/pack_revconfig_init.py)

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DEFAULT_CACHEPACK = os.path.join(REPO, "3rd", "rscache", "tools", "cachepack", "cachepack")
STATEMENT_SUFFIXES = (".groups", ".encoding", ".long.vars", ".xteas.json", ".order")


def read_text(path):
    with open(path, "r", encoding="latin-1") as f:
        return f.read()


def world_revconfig(content, world):
    return os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world)


def world_statements(content, world):
    """{name: absolute path} of the world's revconfig's [statements]."""
    stated = init.read_statements(world_revconfig(content, world))
    if stated is None:
        raise SystemExit("pack_revision_statements: %s: missing; the world states where "
                         "each of its statements is" % world_revconfig(content, world))
    return dict(stated)


def scratch_tree(content, world, rev, work):
    """A copy of what the unpack reads to spell records the tree's way: the
    world's pack files, in the folder `cachepack unpack --rev <rev>` writes
    (pack/<rev>/ of the scratch tree)."""
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(os.path.join(work, "configs"))
    for name in os.listdir(content):
        src = os.path.join(content, name)
        if os.path.isfile(src) and name.endswith(".ini"):
            shutil.copy2(src, os.path.join(work, name))
    if os.path.isdir(os.path.join(content, "fields")):
        shutil.copytree(os.path.join(content, "fields"), os.path.join(work, "fields"))
    world_pack = os.path.join(content, "pack", world)
    work_pack = os.path.join(work, "pack", rev)
    os.makedirs(work_pack)
    for name in os.listdir(world_pack):
        src = os.path.join(world_pack, name)
        if os.path.isfile(src) and name.endswith(".pack"):
            shutil.copy2(src, os.path.join(work_pack, name))
    for name in os.listdir(os.path.join(content, "configs")):
        if name.endswith(".compack"):
            shutil.copy2(os.path.join(content, "configs", name),
                         os.path.join(work, "configs", name))


def unpack(cachepack, cache, rev, content, world, work):
    scratch_tree(content, world, rev, work)
    cmd = [cachepack, "unpack", "--cache", cache, "--rev", rev, "--src", work, "--assets"]
    run = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         universal_newlines=True)
    if run.returncode != 0:
        sys.stderr.write(run.stdout)
        raise SystemExit("pack_revision_statements: cachepack unpack failed (%d)"
                         % run.returncode)


def split_statements(content, world, unpack, rev, apply):
    """What `cachepack unpack` states about the revision's cache that no payload
    says (cp_exact.h, cp_order.h): each `<stem>.groups`, 8_sprites.encoding,
    12_clientscripts.long.vars, 5_maps.xteas.json and all.<type>.order the
    unpack's revconfig states (pack/<rev>/ of the unpack, the world it
    writes), copied to the file the world's revconfig states under the same
    name, where an exact build (torirspack build --exact) reads it. Returns
    (files, files that differ, names the world does not state)."""
    have = init.read_statements(world_revconfig(unpack, rev))
    if have is None:
        raise SystemExit("pack_revision_statements: the unpack wrote no %s"
                         % world_revconfig(unpack, rev))
    want = world_statements(content, world)
    pairs = []
    unstated = []
    for name, src in have:
        if not name.endswith(STATEMENT_SUFFIXES) or not os.path.isfile(src):
            continue
        if name not in want:
            unstated.append(name)
            continue
        pairs.append((src, want[name]))
    differ = []
    for a, b in pairs:
        with open(a, "rb") as f:
            data = f.read()
        have_bytes = None
        if os.path.isfile(b):
            with open(b, "rb") as f:
                have_bytes = f.read()
        if have_bytes == data:
            continue
        differ.append(os.path.relpath(b, content).replace(os.sep, "/"))
        if apply:
            os.makedirs(os.path.dirname(b), exist_ok=True)
            with open(b, "wb") as f:
                f.write(data)
    return len(pairs), differ, unstated


def split_gamevals(content, world, cache, apply):
    """Every group of the cache's gameval index (24), stated as the unpack
    states its raw ones (cachepack cp_names_export_raw_gamevals): the group's
    stored bytes, to the file the world's 24_gamevals.pack line names
    (gamevals/<file>.bin), and its file ids, to the `<name>.memberpack` the
    world's revconfig states. The names in index 24 are the cache's statement
    (which ids are named, and how: `icon_sailing_docks_18x18,60`), not
    something the tree derives; a pure layout names these files
    (pack_revconfig_init.py --pure) and a tree-client layout writes its
    gamevals from the tree's names. Returns (groups, files written, groups
    the world does not state)."""
    import pack_client_records_compare as cmp
    lines = {g: (n, f) for g, n, f in init.gameval_groups(os.path.join(content, "pack", world))}
    want = world_statements(content, world)
    c = cmp.Cache(cache)
    table = c.tables.get(24, {})
    written = 0
    unstated = []
    for group in sorted(table):
        name, file_ = lines.get(group, ("gameval_%d" % group, None))
        if file_ is None:
            unstated.append("24_gamevals.pack group %d (%s): no file(\"...\")" % (group, name))
            continue
        outs = [(os.path.join(content, "gamevals", *file_.split("/")) + ".bin",
                 c.stored(24, group))]
        children = table[group][1]
        if children:
            key = file_.split("/")[-1] + ".memberpack"
            if key not in want:
                unstated.append("[statements] %s" % key)
                continue
            outs.append((want[key],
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
    return len(table), written, unstated


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--rev", default="osrs243", help="the cachepack profile")
    ap.add_argument("--world", help="the world whose files state where each statement is "
                                    "(default: the revision's own world, --rev)")
    ap.add_argument("--cachepack", default=DEFAULT_CACHEPACK)
    ap.add_argument("--work", help="scratch directory (kept)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="report only (the default)")
    mode.add_argument("--apply", action="store_true", help="write the files")
    args = ap.parse_args()
    content = os.path.abspath(args.content)
    world = args.world or args.rev
    work = os.path.abspath(args.work) if args.work else tempfile.mkdtemp(prefix="statements_")
    unpack_dir = os.path.join(work, "unpack")
    unpack(args.cachepack, os.path.abspath(args.cache), args.rev, content, world, unpack_dir)
    count, stale, unstated = split_statements(content, world, unpack_dir, args.rev, args.apply)
    print("statements  %d file(s); %d differ%s" % (count, len(stale),
          (": " + " ".join(stale[:8])) if stale else ""))
    groups, changed, gv_unstated = split_gamevals(content, world, os.path.abspath(args.cache),
                                                  args.apply)
    print("gamevals    %d group(s) of index 24; %d file(s) differ" % (groups, changed))
    unstated += gv_unstated
    for what in unstated:
        print("not stated by %s, not written: %s" % (world, what))
    if not args.work:
        shutil.rmtree(work, ignore_errors=True)
    if unstated or ((stale or changed) and not args.apply):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
