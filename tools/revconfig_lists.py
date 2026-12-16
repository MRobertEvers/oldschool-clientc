#!/usr/bin/env python3
"""What each world's lists build, file by file.

    python3 tools/revconfig_lists.py convert --content <tree> [--only <list>] [world ...]
    python3 tools/revconfig_lists.py check --content <tree> [world ...]

The owner's rule (2026-12-14): a revconfig's lists spell out every file it
builds, one line per file (pack/<world>/<kind>.packsources). `convert`
writes a world's lists from the retired forms (scripts.sources folder and
`<official> -> <copy>` lines, the `[sources] configs` and `[sources] spawns`
folder roots); `check` holds a world's lists to the reader's rules.
"""

import argparse
import os
import re
import sys

# cachepack's config types (3rd/rscache/tools/cachepack/cp_types.c): a file
# whose last extension is one of these is a record file the packer's walk finds.
CONFIG_TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param",
                "seq", "spotanim", "varbit", "varp", "varc", "hitsplat", "healthbar",
                "struct", "mapelement", "dbrow", "dbtable")

COMMENT = ("//", ";", "#")


def is_revision_dir(path):
    return os.path.isfile(os.path.join(path, ".revision"))


def walk(root, keep, enter_marked_root=True):
    """Every file under `root` (dot-names skipped; a subfolder holding
    `.revision` is not entered), sorted by path, for which keep(name)."""
    out = []
    if not os.path.isdir(root):
        return out
    if not enter_marked_root and is_revision_dir(root):
        return out
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if not d.startswith(".")
                             and not is_revision_dir(os.path.join(dirpath, d)))
        for f in filenames:
            if not f.startswith(".") and keep(f):
                out.append(os.path.normpath(os.path.join(dirpath, f)))
    return sorted(out)


def rel(content, path):
    return os.path.relpath(path, content).replace(os.sep, "/")


def read_ini_sources(path):
    """[sources] key -> value of a pack revconfig (no includes followed)."""
    out = {}
    section = None
    with open(path, encoding="utf-8") as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith(";"):
                continue
            m = re.match(r"^\[(.+)\]$", s)
            if m:
                section = m.group(1)
                continue
            if section == "sources" and "=" in s:
                k, v = s.split("=", 1)
                out[k.strip()] = v.split(";")[0].strip()
    return out


# --------------------------------------------------------------------------
# scripts.sources: what sscompile compiles (src/serverscript/ssc_service.c
# SSC_BuildConfigParse, ssc_build.c walk_sources, ssc_symbols.c loaders)
# --------------------------------------------------------------------------

def script_inventory(content, world):
    path = os.path.join(content, "pack", world, OLD_SCRIPTS)
    if not os.path.isfile(path):
        path = os.path.join(content, "pack", world, "script.packsources")
    dirs, arrows, files, comments = [], [], [], 0
    with open(path, encoding="utf-8") as f:
        for line in f:
            s = line.strip()
            if not s:
                continue
            if s.startswith(COMMENT):
                comments += 1
                continue
            if " -> " in s:
                a, b = s.split(" -> ", 1)
                arrows.append((a.strip(), b.strip()))
            elif s.endswith("/"):
                dirs.append(s[:-1])
            else:
                files.append(s)
    def at(p):
        return os.path.normpath(os.path.join(content, p))
    roots = [at(d) for d in dirs]
    excludes = {at(a) for a, _ in arrows}
    rs2 = set(at(p) for p in files if p.endswith(".rs2"))
    constants = set(at(p) for p in files if p.endswith(".constant"))
    dbtables = set()
    for i, root in enumerate(roots):
        others = [r for j, r in enumerate(roots) if j != i and r.startswith(root + os.sep)]

        def under_other(p):
            return any(p.startswith(o + os.sep) for o in others)
        for p in walk(root, lambda f: f.endswith(".rs2")):
            if p not in excludes and not under_other(p):
                rs2.add(p)
        # The first directory is also the constants root (SSC_SymbolsLoadConstantDir
        # walks .constant and .dbtable there); a later one's .constant files are
        # collected and its .dbtable files read (load_symbols' extra roots).
        for p in walk(root, lambda f: f.endswith(".constant")):
            if i == 0 or not under_other(p):
                constants.add(p)
        for p in walk(root, lambda f: f.endswith(".dbtable")):
            dbtables.add(p)
    return {
        "lines_dir": len(dirs), "lines_arrow": len(arrows), "lines_file": len(files),
        "lines_comment": comments, "dirs": dirs, "arrows": arrows,
        "rs2": sorted(rel(content, p) for p in rs2),
        "constant": sorted(rel(content, p) for p in constants),
        "dbtable": sorted(rel(content, p) for p in dbtables),
    }


# --------------------------------------------------------------------------
# [sources] configs: the retired folder walk (what `convert` lists)
# --------------------------------------------------------------------------

def config_files(content, world):
    """{type: [path from the content root]}: the record files the retired
    `[sources] configs` folder roots held, in (first root, path) order."""
    src = read_ini_sources(os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world))
    roots = (src.get("configs") or "").split()
    walked = []
    for r, root in enumerate(roots):
        paths = walk(os.path.join(content, root),
                     lambda f: f.rsplit(".", 1)[-1] in CONFIG_TYPES and "." in f)
        walked += [(0 if r == 0 else 1, p) for p in paths]
    walked.sort()
    found = {}
    for _, p in walked:
        found.setdefault(p.rsplit(".", 1)[-1], []).append(rel(content, p))
    return found


# --------------------------------------------------------------------------
# [sources] spawns (src/torirspack/torirspack_mapspawns.c)
# --------------------------------------------------------------------------

def spawn_inventory(content, world, scripts):
    src = read_ini_sources(os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world))
    roots = (src.get("spawns") or "").split()
    listed = os.path.join(content, "pack", world, "spawn.packsources")
    if not roots and os.path.isfile(listed):
        files = read_packsources(listed, (".spawn",))
        return {"roots": [], "per_root": {}, "files": files, "arrows": 0}
    files = []
    per_root = {}
    for root in roots:
        paths = walk(os.path.join(content, root), lambda f: f.endswith(".spawn"))
        top = os.path.normpath(os.path.join(content, root))
        others = [os.path.normpath(os.path.join(content, o)) for o in roots if o != root]
        others = [o for o in others if o.startswith(top + os.sep)]
        paths = [p for p in paths if not any(p.startswith(o + os.sep) for o in others)]
        per_root[root] = len(paths)
        files += [rel(content, p) for p in paths]
    arrows = [(a, b) for a, b in scripts["arrows"] if a.endswith(".spawn")]
    return {"roots": roots, "per_root": per_root, "files": files, "arrows": len(arrows)}


# --------------------------------------------------------------------------
# The lists: pack/<world>/<kind>.packsources (docs/PACK_REVCONFIG.md, "A
# pack's sources"). The C reader is 3rd/rscache/src/rscache_packsources.c;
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

# The retired names the converter reads (and deletes).
OLD_SCRIPTS = "scripts.sources"
OLD_SPAWNS = "spawns.sources"

CONVERTER = "tools/revconfig_lists.py convert"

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
    raises ValueError naming `path:line` (and the converter, for the retired
    forms)."""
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
                                 "file, the copy in place of the original (run %s)" % (where, s, CONVERTER))
            if s.endswith("/"):
                raise ValueError("%s: \"%s\" names a folder; a pack's sources name every file (run %s)"
                                 % (where, s, CONVERTER))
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
                                "file, the copy in place of the original (run %s)"
                                % (where, s, CONVERTER))
                continue
            if s.endswith("/"):
                problems.append("%s: \"%s\" names a folder; a pack's sources name every file "
                                "(run %s)" % (where, s, CONVERTER))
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


def converted_lists(content, world):
    """{list name: [path]} for a world, from the retired forms: the folder and
    arrow lines of pack/<world>/scripts.sources (or its file lines), the
    `[sources] spawns` folders, the `[sources] configs` walk."""
    s = script_inventory(content, world)
    c = config_files(content, world)
    sp = spawn_inventory(content, world, s)
    out = {"script.packsources": s["rs2"] + s["constant"], "spawn.packsources": sp["files"]}
    for t in RECORD_LISTS:
        out["%s.packsources" % t] = c.get(t, [])
    return out


def convert(content, worlds, only=None):
    """Write each world's lists from the retired forms and delete those (run
    once; then `make pack-revconfig-<world>` drops `[sources] spawns`)."""
    plans = {w: converted_lists(content, w) for w in worlds}
    for w, lists in plans.items():
        for name, paths in lists.items():
            if only and name not in only:
                continue
            write_list(os.path.join(content, "pack", w, name), w, paths)
            print("revconfig_lists: pack/%s/%s: %d file(s)" % (w, name, len(set(paths))))
        for old in (OLD_SCRIPTS, OLD_SPAWNS):
            path = os.path.join(content, "pack", w, old)
            if os.path.isfile(path) and not only:
                os.remove(path)
                print("revconfig_lists: pack/%s/%s: deleted (the retired name)" % (w, old))


# Where a list's files live in a world's (or a revision's) own folders: the
# record files of configs/<w>/ (client sections) and server/scripts/<w>/ (server
# sections); scripts and spawns only under server/scripts/<w>/.
LIST_FOLDERS = {
    "script.packsources": ("server/scripts/%s",),
    "spawn.packsources": ("server/scripts/%s",),
}
for _t in RECORD_LISTS:
    LIST_FOLDERS["%s.packsources" % _t] = ("configs/%s", "server/scripts/%s")


def own_folders(content, world, name):
    """The folders whose `name`-kind files only this world's lists build."""
    return [d % world for d in LIST_FOLDERS[name]
            if os.path.isdir(os.path.join(content, d % world))]


def check(content, worlds, only=None):
    """[problem sentence] for the worlds' lists (`only`: those lists)."""
    problems = []
    names = [n for n in LISTS if not only or n in only]
    for w in worlds:
        listed = {}
        unlisted = set()
        for name in names:
            path = os.path.join(content, "pack", w, name)
            rel_path = "pack/%s/%s" % (w, name)
            if not os.path.isfile(path):
                problems.append("%s: missing (every world has all its lists; run %s)"
                                % (rel_path, CONVERTER))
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
        for n in names:
            kinds = LIST_KINDS[n]
            for folder in own_folders(content, w, n):
                for p in walk(os.path.join(content, folder), lambda f: f.endswith(kinds)):
                    r = rel(content, p)
                    if r in listed.get(n, ()) or r in unlisted:
                        continue
                    problems.append("%s is in no revconfig: pack/%s/%s does not name it (add "
                                    "its line, or `%s %s <why>` to say it is not built)"
                                    % (r, w, n, UNLISTED, r))
    return problems


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("convert")
    p.add_argument("--content", required=True)
    p.add_argument("--only", action="append", choices=LISTS)
    p.add_argument("worlds", nargs="*")
    p = sub.add_parser("check")
    p.add_argument("--content", required=True)
    p.add_argument("--only", action="append", choices=LISTS)
    p.add_argument("worlds", nargs="*")
    args = parser.parse_args(argv)
    if args.cmd == "convert":
        convert(args.content, args.worlds or ["osrs1", "osrs243", "torirs", "torirs_extras"],
                args.only)
        return 0
    if args.cmd == "check":
        worlds = args.worlds or ["osrs1", "osrs243", "torirs", "torirs_extras"]
        problems = check(args.content, worlds, args.only)
        for pr in problems:
            print("revconfig_lists: " + pr)
        print("revconfig_lists: %d world(s), %d problem(s)" % (len(worlds), len(problems)))
        return 1 if problems else 0
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
