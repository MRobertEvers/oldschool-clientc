#!/usr/bin/env python3
"""A world's pack names its own file wherever it has one.

A world (pack/<world>/) states every file it builds, and its own copy of a
group REPLACES the base revision's line: when `<kind>/<world>/<name>` exists
(a map square the editor saved, maps/torirs/m50_50.jm2; a model; a sprite),
the group's line in pack/<world>/<index>_<kind>.pack must say
`file("<world>/<name>")` (or another file of the world's own, a redirect).
A line still naming the revision's file (`file("osrs243/m50_50")`) means a
build reads the OLD bytes and the edit silently does not appear: every build
that does not regenerate the pack first (`torirspack build` by hand, the
committed-pack server caches) would ship it.

And a world's lists name every file it builds (the owner's ruling "Revconfigs
spell out EVERY FILE ALWAYS"; tools/revconfig_lists.py): pack/<world>/
script.packsources, spawn.packsources and every <type>.packsources hold one path
per line, sorted, each once, each a file that exists, no folder line and no
`<official> -> <copy>` line, and a file under the world's own configs/<world>/
or server/scripts/<world>/ that no list names is reported "in no revconfig"
(unless the list says `// unlisted: <path> <why>`).

And no list names a revision's raw dump (server/scripts/<rev>/_unpack/) once
the content repository does not keep it (its .gitignore ignores `_unpack/`):
every record has a home, and a list naming a file a clone does not have would
break every build (docs/UNPACK.md, docs/ORGANIZE.md).

And the tree's worlds are the ones meta.ini's `[worlds] list` names (the id
allocator and every tool read that list; nothing walks pack/ for worlds): a
folder under pack/ the list does not name, and a listed world with no
pack/<world>/pack_revconfig_<world>.ini, are reported.

Unlike `check-pack-revconfigs` this needs no base cache and writes nothing.

    python3 tools/check_world_files.py --content OSRS-Content/osrs-content [world ...]

Exit 1, naming each stale line, when any is found; with no worlds named,
every listed world that has a folder of its own (configs/<w>/.revision) for
the asset lines, and every listed world for the lists.
"""

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import revconfig_lists  # noqa: E402

# Every list a world has: the scripts, the spawn files and each config type's
# record files (until 2026-12-14 only the first two were checked, and a record
# file the editor made with no line in npc.packsources stopped every build).
LISTS = list(revconfig_lists.LISTS)

# Index -> the kind folder a world's own files of it live in
# (tools/pack_revconfig_init.py WORLD_KIND_DIRS, the generator's rule).
KIND_DIRS = {0: "animsets", 1: "framemaps", 3: "interfaces", 4: "synth", 5: "maps",
             6: "songs", 7: "models", 8: "sprites", 9: "textures", 10: "binary",
             12: "scripts", 14: "samples", 15: "patches", 21: "dbindex"}

LINE = re.compile(r'^\s*(\d+)\s*=\s*(\S+)(.*)$')
FILE = re.compile(r'file\("([^"]+)"\)')


def own_files(content, world, kind):
    folder = os.path.join(content, kind, world)
    if not os.path.isdir(folder):
        return set()
    return {e if os.path.isdir(os.path.join(folder, e)) else e.split(".", 1)[0]
            for e in os.listdir(folder) if not e.startswith(".")}


def check_world(content, world):
    """[problem sentence] for one world."""
    problems = []
    pack_dir = os.path.join(content, "pack", world)
    for index, kind in sorted(KIND_DIRS.items()):
        own = own_files(content, world, kind)
        if not own:
            continue
        packs = [f for f in os.listdir(pack_dir) if re.match(r"^%d_[^.]+\.pack$" % index, f)]
        if not packs:
            continue
        path = os.path.join(pack_dir, packs[0])
        with open(path, encoding="utf-8") as f:
            for n, line in enumerate(f, 1):
                m = LINE.match(line)
                if not m or line.lstrip().startswith(";"):
                    continue
                name, rest = m.group(2), m.group(3)
                if name not in own:
                    continue
                stated = FILE.search(rest)
                if stated and stated.group(1).startswith(world + "/"):
                    continue
                problems.append(
                    "pack/%s/%s:%d: %s has the world's own file %s/%s/%s, but the line names %s: a build "
                    "would read the old file (regenerate: make -C src pack-revconfig-%s)"
                    % (world, packs[0], n, name, kind, world, name,
                       'file("%s")' % stated.group(1) if stated else "the cache's group", world))
    return problems


def dump_untracked(content):
    """Whether the content repository ignores the revisions' raw dumps."""
    for d in (content, os.path.dirname(os.path.abspath(content))):
        p = os.path.join(d, ".gitignore")
        if os.path.isfile(p):
            with open(p, encoding="utf-8") as f:
                for line in f:
                    s = line.strip()
                    if s and not s.startswith("#") and "_unpack" in s and not s.startswith("!"):
                        return True
    return False


def dump_lines(content):
    """[problem] for every list line naming a revision's raw dump."""
    out = []
    pack = os.path.join(content, "pack")
    for w in sorted(os.listdir(pack)):
        d = os.path.join(pack, w)
        if not os.path.isdir(d):
            continue
        for f in sorted(os.listdir(d)):
            if not f.endswith(".packsources"):
                continue
            with open(os.path.join(d, f), encoding="utf-8") as fh:
                for n, line in enumerate(fh, 1):
                    if "/_unpack/" in line and not line.lstrip().startswith("//"):
                        out.append("pack/%s/%s:%d: names %s, a revision's raw dump, which the content "
                                   "repository does not keep: give its records homes (docs/ORGANIZE.md)"
                                   % (w, f, n, line.strip()))
    return out


def listed_worlds(content):
    """meta.ini's `[worlds] list`."""
    import configparser
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(os.path.join(content, "meta.ini"))
    return sorted(ini.get("worlds", "list", fallback="").split())


def world_list_problems(content, listed):
    """[problem]: a pack/ folder the list does not name, a listed world with no
    pack/<world>/ folder. Reported, never used to choose what is built."""
    out = []
    pack = os.path.join(content, "pack")
    for w in sorted(os.listdir(pack)):
        if os.path.isdir(os.path.join(pack, w)) and w not in listed:
            out.append("pack/%s/: a world folder meta.ini's [worlds] list does not name" % w)
    for w in listed:
        if not os.path.isdir(os.path.join(pack, w)):
            out.append("meta.ini [worlds] list names %s, which has no pack/%s/ folder" % (w, w))
    return out


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--content", required=True)
    parser.add_argument("worlds", nargs="*")
    args = parser.parse_args(argv)
    tree_worlds = listed_worlds(args.content)
    worlds = args.worlds or [w for w in tree_worlds
                             if os.path.isfile(os.path.join(args.content, "configs", w, ".revision"))]
    problems = []
    for w in worlds:
        problems += check_world(args.content, w)
    listed = args.worlds or [w for w in tree_worlds
                             if os.path.isfile(os.path.join(args.content, "pack", w, "pack_revconfig_%s.ini" % w))]
    list_problems = revconfig_lists.check(args.content, listed, LISTS)
    if not args.worlds:
        list_problems += world_list_problems(args.content, tree_worlds)
    if dump_untracked(args.content):
        list_problems += dump_lines(args.content)
    for p in problems + list_problems:
        print("check_world_files: " + p)
    print("check_world_files: %d world(s), %d stale line(s); %d world(s)' lists, %d problem(s)"
          % (len(worlds), len(problems), len(listed), len(list_problems)))
    return 1 if problems or list_problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
