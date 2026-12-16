#!/usr/bin/env python3
"""Every world's pack files are valid: each line names a file that exists.

Every file in pack/<world>/ is hand-kept source; nothing regenerates it. A
tool or the editor that makes a file a world packs writes that world's line
itself. This check holds the files to what a build reads, for every world
meta.ini's `[worlds] list` names (or the worlds named), from
pack/<world>/pack_revconfig_<world>.ini:

  - every pack file its [dat2_pack:client] and [dat2_pack:server] sections
    name exists (index 33, the compiled scripts.pack, is a build output);
  - every line of each index pack parses: `<id> = <name> [hashcode(N) |
    hashname("...")] [file("...")]`, or in index 2 and 32 `<id> = <name> @
    <table>.pack`; no id and no name is stated twice in one file;
  - every file("x") names a file that exists under the index's kind folder
    (maps/, models/, configs/, ...): <folder>/<x> is a folder, or
    <folder>/<dir of x>/ holds <base of x> or <base of x>.<ext> (index 2 and
    24 read <folder>/<x>.bin); a raw config line (index 2, no `@`) names its
    file; the folder a file is in means nothing, a line may name any world's;
  - every `@ <table>.pack` exists in the world's folder;
  - the client group list agrees: every typed line of the server's index 2
    is typed the same (id, table) in the client's, every config type's id
    table in the folder is named by the server's index 2 or 32, and when
    [statements] names `2_configs.groups` the client's index 2 states exactly
    its groups;
  - every [statements] value is a file that exists, no key twice; `[sources]
    statements` / `keys` and a `[world]` section are reported as retired.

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

It runs before every world build: it reads directory listings, never hashes,
needs no base cache and writes nothing.

    python3 tools/check_world_files.py --content OSRS-Content/osrs-content [world ...]

Exit 1, naming each problem by file:line, when any is found.
"""

import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import revconfig_lists  # noqa: E402
from name_ids import listed_worlds  # noqa: E402

# Every list a world has: the scripts, the spawn files and each config type's
# record files (until 2026-12-14 only the first two were checked, and a record
# file the editor made with no line in npc.packsources stopped every build).
LISTS = list(revconfig_lists.LISTS)

# Index -> the kind folder its groups' files are under (cachepack's asset
# table, 3rd/rscache/tools/cachepack/cp_assets.c; index 2 and 24 are raw
# groups, cp_revconfig.c rv_raw_group: <folder>/<file>.bin).
KIND_DIRS = {0: "animsets", 1: "framemaps", 2: "configs", 3: "interfaces", 4: "synth", 5: "maps",
             6: "songs", 7: "models", 8: "sprites", 9: "textures", 10: "binary", 11: "jingles",
             12: "scripts", 13: "fonts", 14: "samples", 15: "patches", 17: "defaults",
             18: "worldmap/geography", 19: "worldmap/areas", 20: "worldmap/ground", 21: "dbindex",
             22: "animayas", 24: "gamevals"}
RAW_BIN = (2, 24)
# Indexes whose lines may name a table (`<id> = <type> @ <type>.pack`).
TABLE_INDEXES = (2, 32)
# Indexes whose lines with no file() are written by the packer, not read:
# the gamevals (from the names), the server-only index and the map spawns.
WRITTEN_INDEXES = (24, 32, 34)
# The compiled scripts.pack: a build output, not a pack file of the world.
SCRIPTS_INDEX = 33

GROUP_LINE = re.compile(r'^(\d+)\s*=\s*([^\s=@"]+)'
                        r'(?:\s+(?:hashcode\((?:-?\d+|-?0[xX][0-9A-Fa-f]+)\)|hashname\("(?:[^"\\]|\\.)*"\)))?'
                        r'(?:\s+file\("([^"\\]*)"\))?$')
TABLE_LINE = re.compile(r'^(\d+)\s*=\s*([^\s=@"]+)\s*@\s*(\S+)$')
SECTION = re.compile(r"^\[([^\]]+)\]$")
GROUPS_ID = re.compile(r"^group=(\d+)\b")


def cut(line):
    """`line` without its comment and surrounding space, as the packer reads
    it (rscache_packrevconfig.c: `;` anywhere, ` //` after a space, a
    leading `#` or `//`)."""
    stop = line.find(";")
    if stop < 0:
        stop = len(line)
    m = re.search(r"\s//", line[:stop])
    if m:
        stop = m.start()
    s = line[:stop].strip()
    if s.startswith("#") or s.startswith("//"):
        return ""
    return s


def read_lines(path):
    with open(path, encoding="utf-8") as f:
        return [(n, cut(line)) for n, line in enumerate(f, 1)]


def read_ini(path):
    """[(section, key, value, line)] of a revconfig, in file order (a key
    stated twice is two entries)."""
    out = []
    section = None
    for n, s in read_lines(path):
        if not s:
            continue
        m = SECTION.match(s)
        if m:
            section = m.group(1).strip()
            out.append((section, None, None, n))
            continue
        if "=" in s:
            k, v = s.split("=", 1)
            out.append((section, k.strip(), v.strip(), n))
    return out


class Listings:
    """Directory listings, read once each: {dir: (entries, stems)}, where
    stems hold every entry and every leading part of it before a `.`."""

    def __init__(self):
        self.cache = {}

    def get(self, d):
        got = self.cache.get(d)
        if got is None:
            entries = set(os.listdir(d)) if os.path.isdir(d) else set()
            stems = set(entries)
            for e in entries:
                at = e.find(".", 1)
                while at > 0:
                    stems.add(e[:at])
                    at = e.find(".", at + 1)
            got = (entries, stems)
            self.cache[d] = got
        return got

    def exists(self, folder, x, raw_bin):
        d, base = os.path.split(os.path.join(folder, x))
        entries, stems = self.get(d)
        if raw_bin:
            return base + ".bin" in entries
        return base in stems


def bad_path(x):
    """Why file("x") is not a relative path the packer reads, or None."""
    if not x:
        return "is empty"
    if x.startswith("/") or "\\" in x or ".." in x.split("/"):
        return "is not a relative `/` path with no `..`"
    return None


def check_pack(content, world, index, name, path, listings, problems):
    """Problems of one index pack; returns {id: (name, table or None, line)}."""
    shown = "pack/%s/%s" % (world, name)
    groups = {}
    names = {}
    folder = os.path.join(content, KIND_DIRS[index]) if index in KIND_DIRS else None
    for n, s in read_lines(path):
        if not s:
            continue
        at = "%s:%d" % (shown, n)
        table = None
        m = TABLE_LINE.match(s) if "@" in s.split('"', 1)[0] else None
        if m:
            ident, group = int(m.group(1)), m.group(2)
            table = m.group(3)
            x = None
            if index not in TABLE_INDEXES:
                problems.append("%s: %s names a table, which only index 2 and 32 lines do." % (at, group))
            elif not os.path.isfile(os.path.join(os.path.dirname(path), table)):
                problems.append("%s: %s names the table %s, which pack/%s/ does not hold." % (at, group, table, world))
        else:
            m = GROUP_LINE.match(s)
            if not m:
                problems.append("%s: '%s' is not a group line (`<id> = <name> [hashcode(N)|hashname(\"..\")] "
                                "[file(\"..\")]`%s)." % (at, s, " or `<id> = <name> @ <table>.pack`"
                                                          if index in TABLE_INDEXES else ""))
                continue
            ident, group, x = int(m.group(1)), m.group(2), m.group(3)
        if ident in groups:
            problems.append("%s: group %d is stated twice (first at line %d)." % (at, ident, groups[ident][2]))
        else:
            groups[ident] = (group, table, n)
        if group in names:
            problems.append("%s: %s is stated twice (first at line %d)." % (at, group, names[group]))
        else:
            names[group] = n
        if table is not None:
            continue
        if x is None:
            if index == 2:
                problems.append("%s: the raw config group %s names no file (`file(\"<world>/%s\")`, "
                                "configs/<world>/%s.bin)." % (at, group, group, group))
                continue
            if index in WRITTEN_INDEXES:
                continue
            x = group   # the packer reads the group's name as its file
        why = bad_path(x)
        if why:
            problems.append('%s: %s\'s file("%s") %s.' % (at, group, x, why))
            continue
        if folder is None:
            problems.append('%s: %s names file("%s"), but index %d keeps no files a build reads.'
                            % (at, group, x, index))
            continue
        if not listings.exists(folder, x, index in RAW_BIN):
            problems.append('%s: %s names %s, which is no file under %s/%s.'
                            % (at, group, 'file("%s")' % x if m.group(3) is not None else "no file (its name is read)",
                               KIND_DIRS[index], " (it reads %s.bin)" % x if index in RAW_BIN else ""))
    return groups


def check_world(content, world, listings=None):
    """[problem sentence] for one world's revconfig and pack files."""
    listings = listings or Listings()
    problems = []
    folder = os.path.join(content, "pack", world)
    ini_name = "pack_revconfig_%s.ini" % world
    ini = os.path.join(folder, ini_name)
    shown_ini = "pack/%s/%s" % (world, ini_name)
    if not os.path.isfile(ini):
        return ["pack/%s/: the world has no %s." % (world, ini_name)]
    entries = read_ini(ini)
    packs = {}       # (output, index) -> pack file name
    statements = {}
    seen_sections = set()
    for section, key, value, n in entries:
        at = "%s:%d" % (shown_ini, n)
        if key is None:
            if section == "world":
                problems.append("%s: the [world] section is retired (nothing derives a world's lines from "
                                "asset folders): remove it." % at)
            if section in seen_sections:
                problems.append("%s: [%s] is stated twice." % (at, section))
            seen_sections.add(section)
            continue
        if section == "sources" and key in ("statements", "keys"):
            problems.append("%s: `%s =` in [sources] is retired: name each statement file in a [statements] "
                            "section." % (at, key))
        elif section == "statements":
            if key in statements:
                problems.append("%s: statement %s is stated twice (first at line %d)."
                                % (at, key, statements[key][1]))
                continue
            statements[key] = (value, n)
            if not os.path.isfile(os.path.join(folder, value)):
                problems.append("%s: statement %s names %s, which is no file." % (at, key, value))
        elif section in ("dat2_pack:client", "dat2_pack:server") and key.isdigit():
            index = int(key)
            if index == SCRIPTS_INDEX:
                continue
            output = section.split(":", 1)[1]
            if not os.path.isfile(os.path.join(folder, value)):
                problems.append("%s: index %d's pack file %s does not exist." % (at, index, value))
                continue
            packs[(output, index)] = value
    read = {}        # pack file name -> its groups
    by_output = {}
    for (output, index), name in sorted(packs.items(), key=lambda kv: (kv[0][1], kv[0][0])):
        if name not in read:
            read[name] = check_pack(content, world, index, name, os.path.join(folder, name), listings, problems)
        by_output[(output, index)] = (name, read[name])
    problems += client_list_problems(world, folder, by_output, statements)
    return problems


def client_list_problems(world, folder, by_output, statements):
    """The client group list agrees with the server's and the statements."""
    out = []
    client = by_output.get(("client", 2))
    server = by_output.get(("server", 2))
    if client and server:
        cname, cgroups = client
        sname, sgroups = server
        for ident, (group, table, n) in sorted(sgroups.items()):
            if table is None:
                continue
            c = cgroups.get(ident)
            if not c or c[1] != table or c[0] != group:
                out.append("pack/%s/%s:%d: %s @ %s (group %d) has no such typed line in %s."
                           % (world, sname, n, group, table, ident, cname))
    if server:
        named = {t for _g, t, _n in server[1].values() if t}
        other = by_output.get(("server", 32))
        if other:
            named |= {t for _g, t, _n in other[1].values() if t}
        for t in revconfig_lists.CONFIG_TYPES:
            table = "%s.pack" % t
            if os.path.isfile(os.path.join(folder, table)) and table not in named:
                out.append("pack/%s/%s: the %s id table is named by no typed line of %s (or the server's "
                           "index 32)." % (world, table, t, server[0]))
    stated = statements.get("2_configs.groups")
    if stated and client:
        path = os.path.join(folder, stated[0])
        if os.path.isfile(path):
            want = set()
            with open(path, encoding="utf-8") as f:
                for line in f:
                    m = GROUPS_ID.match(line.strip())
                    if m:
                        want.add(int(m.group(1)))
            have = set(client[1])
            extra = sorted(have - want)
            missing = sorted(want - have)
            if extra:
                out.append("pack/%s/%s: group(s) %s are not groups %s states."
                           % (world, client[0], ", ".join(map(str, extra)), stated[0]))
            if missing:
                out.append("pack/%s/%s: group(s) %s that %s states have no line."
                           % (world, client[0], ", ".join(map(str, missing)), stated[0]))
    return out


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
    worlds = args.worlds or [w for w in tree_worlds if os.path.isdir(os.path.join(args.content, "pack", w))]
    listings = Listings()
    problems = []
    for w in worlds:
        problems += check_world(args.content, w, listings)
    listed = args.worlds or [w for w in tree_worlds
                             if os.path.isfile(os.path.join(args.content, "pack", w, "pack_revconfig_%s.ini" % w))]
    list_problems = revconfig_lists.check(args.content, listed, LISTS)
    if not args.worlds:
        list_problems += world_list_problems(args.content, tree_worlds)
    if dump_untracked(args.content):
        list_problems += dump_lines(args.content)
    for p in problems + list_problems:
        print("check_world_files: " + p)
    print("check_world_files: %d world(s)' pack files, %d problem(s); %d world(s)' lists, %d problem(s)"
          % (len(worlds), len(problems), len(listed), len(list_problems)))
    return 1 if problems or list_problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
