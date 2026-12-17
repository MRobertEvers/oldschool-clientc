#!/usr/bin/env python3
"""What each world's lists build, file by file.

    python3 tools/revconfig_lists.py check --content <tree> [world ...]

The owner's rule (2026-12-14): a revconfig's lists spell out every file it
builds, one line per file (pack/<world>/<kind>.packsources). `check` holds a
world's lists to the reader's rules, and reports a file of the world's own
(content_layout.split names its world) that no list names.
(`convert`, which wrote the lists from the retired folder and arrow forms,
ran once in 2026-12 and is gone.)
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402

# cachepack's config types (3rd/rscache/tools/cachepack/cp_types.c): a file
# whose last extension is one of these is a record file.
CONFIG_TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param",
                "seq", "spotanim", "varbit", "varp", "varc", "hitsplat", "healthbar",
                "struct", "mapelement", "dbrow", "dbtable")

COMMENT = ("//", ";", "#")


def rel(content, path):
    return os.path.relpath(path, content).replace(os.sep, "/")


# --------------------------------------------------------------------------
# The lists: pack/<world>/<kind>.packsources (docs/PACK_REVCONFIG.md, "Sources and includes").
# The C reader is 3rd/rscache/src/rscache_packsources.c;
# read_packsources below is the python one. Same rules.
# --------------------------------------------------------------------------

# Every config type has its list: the record files the packer reads for it.
RECORD_LISTS = CONFIG_TYPES

LISTS = ("script.packsources", "spawn.packsources") + tuple(
    "%s.packsources" % t for t in RECORD_LISTS)

# What each list may name, by extension.
LIST_KINDS = {
    "script.packsources": (".rs2", ".constant"),
    "spawn.packsources": (".spawn",),
}
for _t in RECORD_LISTS:
    LIST_KINDS["%s.packsources" % _t] = ("." + _t,)

# What a list line in a retired form is told (the converter that rewrote them is gone).
EVERY_FILE = "write one line per file instead"

HEADERS = {
    "script.packsources":
        "// The files sscompile compiles for the %(world)s world: every script (.rs2)\n"
        "// and every constant file, one path from the content root per line, sorted.\n"
        "// Nothing else is compiled; a file is in no revconfig until a list names it.\n"
        "// A world with its own version of a script names that file instead.\n",
    "spawn.packsources":
        "// The .spawn files the %(world)s world builds, one path from the content root\n"
        "// per line, in load order (an npc's roster position): a new file goes at the\n"
        "// end, a renamed or replaced file keeps its line's place. Never re-sorted.\n",
}
# The lists whose order is behaviour: the spawn files load in list order (the
# server's npc roster order). Every other list is sorted by path; its order
# reaches no pack (records pack by id, sscompile sorts the scripts itself).
ORDERED = ("spawn.packsources",)
for _t in RECORD_LISTS:
    HEADERS["%s.packsources" % _t] = (
        "// The .%s record files the %%(world)s world builds, one path from the content\n"
        "// root per line, sorted. Nothing else is read for its %s records.\n" % (_t, _t))

UNLISTED = "// unlisted:"


def read_packsources(path, kinds):
    """The paths a `.packsources` file names, in order. A folder line, an
    `<official> -> <copy>` line, another kind's file or a file named twice
    raises ValueError naming `path:line`."""
    out = []
    seen = {}
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            s = line.strip()
            if not s or s.startswith(COMMENT):
                continue
            where = "%s:%d" % (path, n)
            if " -> " in s:
                raise ValueError("%s: `%s` swaps one file for another; a pack's sources name every "
                                 "file, the copy in place of the original (%s)" % (where, s, EVERY_FILE))
            if s.endswith("/"):
                raise ValueError("%s: \"%s\" names a folder; a pack's sources name every file (%s)"
                                 % (where, s, EVERY_FILE))
            if not s.endswith(kinds):
                raise ValueError("%s: \"%s\" is not a %s file" % (where, s, " or ".join(kinds)))
            if s in seen:
                raise ValueError("%s: %s is named twice (first on line %d)" % (where, s, seen[s]))
            seen[s] = n
            out.append(s)
    return out


def read_list(path):
    """(entries [(line, path)], unlisted {path}, problems [sentence]) of one list."""
    entries, unlisted, problems = [], set(), []
    name = os.path.basename(path)
    kinds = LIST_KINDS[name]
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            s = line.strip()
            if not s:
                continue
            if s.startswith(UNLISTED):
                unlisted.add(s[len(UNLISTED):].split()[0] if s[len(UNLISTED):].split() else "")
                continue
            if s.startswith(COMMENT):
                continue
            where = "%s:%d" % (path, n)
            if " -> " in s:
                problems.append("%s: `%s` swaps one file for another; a pack's sources name every "
                                "file, the copy in place of the original (%s)"
                                % (where, s, EVERY_FILE))
                continue
            if s.endswith("/"):
                problems.append("%s: \"%s\" names a folder; a pack's sources name every file "
                                "(%s)" % (where, s, EVERY_FILE))
                continue
            if not s.endswith(kinds):
                problems.append("%s: \"%s\" is not a %s file" % (where, s, " or ".join(kinds)))
                continue
            entries.append((n, s))
    return entries, unlisted, problems


def write_list(path, world, paths):
    name = os.path.basename(path)
    text = HEADERS[name] % {"world": world}
    if name in ORDERED:
        ordered = list(dict.fromkeys(paths))   # the given order, each once
    else:
        ordered = sorted(set(paths))
    text += "".join(p + "\n" for p in ordered)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def own_files(content, worlds):
    """{world: [path]}: the files of the tree the layout puts in one of
    `worlds`' own folders (content_layout.split), sorted. A report's input
    only: what a world builds is what its lists name, nothing else."""
    out = {w: [] for w in worlds}
    every = content_layout.worlds(content)
    top = os.path.join(content, content_layout.SCRIPTS)
    for dirpath, dirnames, filenames in os.walk(top):
        dirnames[:] = sorted(d for d in dirnames if not d.startswith("."))
        for f in filenames:
            if f.startswith("."):
                continue
            r = rel(content, os.path.join(dirpath, f))
            if content_layout.is_dump(r):
                continue
            home = content_layout.split(r, every)
            if home and home[1] in out:
                out[home[1]].append(r)
    for w in out:
        out[w].sort()
    return out


def check(content, worlds, only=None):
    """[problem sentence] for the worlds' lists (`only`: those lists)."""
    problems = []
    names = [n for n in LISTS if not only or n in only]
    own = own_files(content, worlds)
    for w in worlds:
        listed = {}
        unlisted = set()
        for name in names:
            path = os.path.join(content, "pack", w, name)
            rel_path = "pack/%s/%s" % (w, name)
            if not os.path.isfile(path):
                problems.append("%s: missing (every world has all its lists)" % rel_path)
                continue
            entries, quiet, bad = read_list(path)
            problems += [b.replace(path, rel_path) for b in bad]
            unlisted |= quiet
            seen = {}
            prev = None
            for n, p in entries:
                where = "%s:%d" % (rel_path, n)
                if p in seen:
                    problems.append("%s: %s is named twice (first on line %d)" % (where, p, seen[p]))
                    continue
                seen[p] = n
                if prev is not None and p < prev and name not in ORDERED:
                    problems.append("%s: %s is out of order (the lists are sorted by path; "
                                    "only spawn.packsources keeps its load order)" % (where, p))
                prev = p
                if not os.path.isfile(os.path.join(content, p)):
                    problems.append("%s: %s does not exist" % (where, p))
                listed.setdefault(name, set()).add(p)
        for r in own[w]:
            for n in names:
                if not r.endswith(LIST_KINDS[n]):
                    continue
                if r in listed.get(n, ()) or r in unlisted:
                    continue
                problems.append("%s is in no revconfig: pack/%s/%s does not name it (add "
                                "its line, or `%s %s <why>` to say it is not built)"
                                % (r, w, n, UNLISTED, r))
    return problems


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("check")
    p.add_argument("--content", required=True)
    p.add_argument("--only", action="append", choices=LISTS)
    p.add_argument("worlds", nargs="*")
    args = parser.parse_args(argv)
    worlds = args.worlds or content_layout.worlds(args.content)
    problems = check(args.content, worlds, args.only)
    for pr in problems:
        print("revconfig_lists: " + pr)
    print("revconfig_lists: %d world(s), %d problem(s)" % (len(worlds), len(problems)))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
