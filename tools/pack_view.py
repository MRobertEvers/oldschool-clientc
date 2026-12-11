#!/usr/bin/env python3
"""Lay out a revision's build source from its pack files, for cachepack.

    python3 tools/pack_view.py --content <tree> --rev osrs1 --out <dir>

A revision filed into the shared asset folders (tools/content_assets.py)
names each group's bytes on its pack line: `id=name file("<path>")`, the
path under the folder the pack file's `// files: <kind>/` line names. The
name is the group's symbol (what its clientscripts and records call it); the
path is where the bytes are, often another revision's file. cachepack reads
a group from `<kind>/<name>.*`, so this writes a directory that is the
content tree as cachepack expects it for that revision:

  <out>/<kind>/<name><suffix>     -> <tree>/<kind>/<path><suffix>, per line
  <out>/pack/<rev>/<n>_<x>.pack   the pack files with `file("...")` and the
                                  name hash taken off (the revconfig's form)
  <out>/pack/<n>_<x>.pack         the same with the name hash kept (the
                                  names cachepack's symbol tables read)
  <out>/pack/<n>_<x>.pack         the same (cachepack's symbol tables read them there)
  <out>/pack/<rev>/*              every other file there, linked
  <out>/meta.ini                  -> <tree>/pack/<rev>/meta.ini
  <out>/configs/<rev>, <out>/configs/<file>   -> <tree>/configs/<rev>(/<file>)
  <out>/<anything else>           -> <tree>/<anything else> (server/, fields/, ...)

so the revconfig's relative paths mean the same files in both. `<out>` is
replaced whole on every run. Nothing in the tree is written.
"""

import argparse
import os
import re
import shutil
import sys

PACK_FILE = re.compile(r"^(\d+)_([a-z0-9_]+)\.pack$")
FILE_ATTR = re.compile(r'\s+file\("([^"]*)"\)')
# The cache's own name hash on a line; the revconfig takes it from the
# `<n>_<x>.hashes` file the generator writes (its [name_hashes]).
HASH_ATTR = re.compile(r'\s+(?:hashcode\(-?\d+\)|hashname\("(?:[^"\\]|\\.)*"\))')
KIND = re.compile(r"^//\s*files:\s*([A-Za-z0-9_]+)/\s*$")


def die(message):
    sys.exit("pack_view: " + message)


def link(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.lexists(dst):
        if os.path.realpath(dst) == os.path.realpath(src):
            return
        die("%s is named twice (%s and %s)" % (dst, os.path.realpath(dst), src))
    os.symlink(src, dst)


_LISTING = {}


def by_stem(directory):
    """{stem: [file name]} of a directory's files, read once."""
    if directory not in _LISTING:
        index = {}
        for f in os.listdir(directory) if os.path.isdir(directory) else []:
            dot = f.find(".")
            if dot > 0 and os.path.isfile(os.path.join(directory, f)):
                index.setdefault(f[:dot], []).append(f)
        _LISTING[directory] = index
    return _LISTING[directory]


def group_files(root, path):
    """(suffix, file) of the group at <root>/<path>: `path.*` and `path/...`."""
    out = []
    d = os.path.join(root, path)
    if os.path.isdir(d):
        for parent, _, files in os.walk(d):
            for f in files:
                full = os.path.join(parent, f)
                out.append(("/" + os.path.relpath(full, d).replace(os.sep, "/"), full))
    parent, _, base = path.rpartition("/")
    pd = os.path.join(root, parent)
    for f in by_stem(pd).get(base, []):
        out.append((f[len(base):], os.path.join(pd, f)))
    return sorted(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", required=True)
    ap.add_argument("--rev", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    tree = os.path.abspath(args.content)
    out = os.path.abspath(args.out)
    pack_dir = os.path.join(tree, "pack", args.rev)
    if not os.path.isdir(pack_dir):
        die("%s is not a directory" % pack_dir)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    kinds = set()
    groups = 0
    for f in sorted(os.listdir(pack_dir)):
        src = os.path.join(pack_dir, f)
        dst = os.path.join(out, "pack", args.rev, f)
        m = PACK_FILE.match(f)
        with open(src, "r", encoding="utf-8") as fh:
            lines = fh.read().splitlines() if m else None
        kind = KIND.match(lines[0]).group(1) if lines and KIND.match(lines[0]) else None
        if kind is None:
            # Not the marker: in the view the revision's pack folder is the
            # build's own, and its inputs walk must see it.
            if f != ".revision":
                link(src, dst)
            continue
        kinds.add(kind)
        plain = []
        for n, line in enumerate(lines, 1):
            fm = FILE_ATTR.search(line)
            if not fm:
                plain.append(line)
                continue
            name = line.split("=", 1)[1].split()[0]
            got = group_files(os.path.join(tree, kind), fm.group(1))
            if not got:
                die("%s:%d: no %s/%s" % (src, n, kind, fm.group(1)))
            for suffix, full in got:
                link(full, os.path.join(out, kind, name + suffix))
            plain.append(FILE_ATTR.sub("", line, count=1))
            groups += 1
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "w", encoding="utf-8") as fh:
            fh.write("\n".join(HASH_ATTR.sub("", l, count=1) for l in plain) + "\n")
        # And where cachepack's symbol tables look for an index's names (a
        # clientscript's `kr_picklock:7`), with their hashes:
        # <content>/pack/<n>_<index>.pack.
        names = os.path.join(out, "pack", f)
        with open(names, "w", encoding="utf-8") as fh:
            fh.write("\n".join(plain) + "\n")
    link(os.path.join(pack_dir, "meta.ini"), os.path.join(out, "meta.ini"))
    # cachepack reads a type's records from `<content>/configs/` itself:
    # there, the revision's own, file by file (and under configs/<rev>, as
    # the revconfig spells them).
    cfg = os.path.join(tree, "configs", args.rev)
    link(cfg, os.path.join(out, "configs", args.rev))
    for f in sorted(os.listdir(cfg)):
        link(os.path.join(cfg, f), os.path.join(out, "configs", f))
    # The name tables world.ini [names] states, where sscompile's --pack finds
    # them: <out>/names/<ns>.pack.
    world = os.path.join(pack_dir, "world.ini")
    if os.path.isfile(world):
        import configparser
        ini = configparser.ConfigParser(inline_comment_prefixes=(";",), allow_no_value=True,
                                        delimiters=("=",))
        ini.optionxform = str
        ini.read(world)
        if ini.has_section("names"):
            for ns, path in ini.items("names"):
                link(os.path.join(tree, path), os.path.join(out, "names", ns + ".pack"))
    for entry in sorted(os.listdir(tree)):
        # The tree's lanes are 243's: a revision's world has none unless its
        # pack names them ("Nothing inherits").
        if entry in kinds or entry in ("pack", "configs", "meta.ini", "names", "ported", "port"):
            continue
        link(os.path.join(tree, entry), os.path.join(out, entry))
    print("pack_view: %s: %d group(s) over %d folder(s) in %s" % (args.rev, groups, len(kinds), out))


if __name__ == "__main__":
    main()
