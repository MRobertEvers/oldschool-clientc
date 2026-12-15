#!/usr/bin/env python3
"""What each world's lists build, file by file.

    python3 tools/revconfig_lists.py inventory --content <tree> [world ...]
    python3 tools/revconfig_lists.py overrides --content <tree>
    python3 tools/revconfig_lists.py convert --content <tree> [--only <list>] [world ...]
    python3 tools/revconfig_lists.py check --content <tree> [world ...]

The owner's rule (2026-12-14): a revconfig's lists spell out every file it
builds, one line per file. Today three inputs do not: scripts.sources has
folder lines and `<official> -> <copy>` lines, `[sources] configs` names
folder roots whose files are merged key by key in rank order
(cp_merge_rank_for), and `[sources] spawns` names folder roots.

`inventory` reads a world the way today's readers do and prints what those
folder forms expand to: the files each list would name, the records more
than one file states, the keys stated twice (and by which kinds of file),
and the except() names on the config pack lines. It writes nothing.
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
# [sources] configs: the packer's walk and merge (cp_revconfig.c cp_rev_open,
# cp_walk.c, cp_merge.c cp_merge_rank_for)
# --------------------------------------------------------------------------

def merge_rank(i, path):
    if i == 0:
        return 0
    if os.path.isfile(os.path.join(os.path.dirname(path), ".revision")):
        return 1
    return 2 if ".generated." in os.path.basename(path) else 3


RANK_KIND = {0: "export", 1: "world", 2: "generated", 3: "authored"}


def parse_records(path, only=None):
    """{record: {key: value}} of a record file; keys of map fields are
    `param:<name>` / `data:<column>`. With `only`, records outside it are skipped."""
    out = {}
    cur = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith(COMMENT):
                continue
            if s[0] == "[" and s.endswith("]"):
                name = s[1:-1]
                cur = None if (only is not None and name not in only) else out.setdefault(name, {})
                continue
            if cur is None or "=" not in s:
                continue
            k, v = s.split("=", 1)
            k = k.strip()
            v = v.split(" //")[0].strip()
            if k in ("param", "data"):
                k = "%s:%s" % (k, v.split(",", 1)[0].strip())
            cur[k] = v
    return out


def family(key, stems):
    m = re.match(r"^([a-z_]+?)\d+[a-z]?$", key)
    if m and m.group(1) in stems:
        return m.group(1)
    return key


def config_inventory(content, world, cache, samples=None, parse=True):
    src = read_ini_sources(os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world))
    roots = (src.get("configs") or "").split()
    found = {}  # type -> [path] in (root rank, path) order
    files_per_root = {}
    walked = []
    for r, root in enumerate(roots):
        paths = walk(os.path.join(content, root),
                     lambda f: f.rsplit(".", 1)[-1] in CONFIG_TYPES and "." in f)
        files_per_root[root] = len(paths)
        walked += [(0 if r == 0 else 1, p) for p in paths]
    walked.sort()
    for _, p in walked:
        found.setdefault(p.rsplit(".", 1)[-1], []).append(p)
    result = {"roots": roots, "files_per_root": files_per_root, "types": {}}
    for t, paths in sorted(found.items()):
        if not parse:
            result["types"][t] = {"paths": [rel(content, p) for p in paths]}
            continue
        layers = []
        for i, p in enumerate(paths):
            if i == 0:
                layers.append((0, p, None))  # parsed lazily: only the names others state
                continue
            if p not in cache:
                cache[p] = parse_records(p)
            layers.append((merge_rank(i, p), p, cache[p]))
        names = set()
        for _, _, recs in layers[1:]:
            names |= set(recs)
        key0 = (paths[0], frozenset(names))
        if key0 not in cache:
            cache[key0] = parse_records(paths[0], only=names)
        layers[0] = (0, paths[0], cache[key0])
        stems = set()
        for _, _, recs in layers:
            for keys in recs.values():
                stems |= {k for k, v in keys.items() if v == "default" and k.isalpha()}
        multi = 0
        twice = 0
        twice_default = 0
        twice_equal = 0
        pairs = {}
        whole = 0  # records a world file states that the export also states
        for name in names:
            stated = [(rank, p, recs[name]) for rank, p, recs in layers if name in recs]
            if len(stated) < 2:
                continue
            multi += 1
            if any(r == 1 for r, _, _ in stated) and any(r == 0 for r, _, _ in stated):
                whole += 1
            seen = {}
            for rank, p, keys in stated:
                mine = {}
                for k, v in keys.items():
                    mine.setdefault(family(k, stems), v)
                for fk, v in mine.items():
                    if fk in seen:
                        prev_rank, prev_v, prev_p = seen[fk]
                        if prev_v == "default":
                            twice_default += 1
                        elif prev_v == v:
                            twice_equal += 1
                        else:
                            twice += 1
                        pair = "%s>%s" % (RANK_KIND[prev_rank], RANK_KIND[rank])
                        pairs[pair] = pairs.get(pair, 0) + 1
                        if samples is not None and len(samples.setdefault(pair, [])) < 4:
                            samples[pair].append("%s [%s] %s: %s=%s (%s) then %s"
                                                 % (t, name, fk, rel(content, prev_p), prev_v,
                                                    RANK_KIND[prev_rank], rel(content, p)))
                for fk, v in mine.items():
                    seen[fk] = (rank, v, p)
        ranks = {}
        for rank, p, _ in layers:
            ranks[RANK_KIND[rank]] = ranks.get(RANK_KIND[rank], 0) + 1
        result["types"][t] = {
            "files": len(paths), "by_kind": ranks, "records_in_overlays": len(names),
            "records_multi": multi, "world_restates_export": whole, "keys_twice": twice,
            "keys_over_default": twice_default, "keys_equal": twice_equal, "pairs": pairs,
            "paths": [rel(content, p) for p in paths]}
    # except() on the config pack lines
    excepts = 0
    for f in ("2_configs.pack", "2_configs.client.pack", "2_configs.server.pack"):
        p = os.path.join(content, "pack", world, f)
        if os.path.isfile(p):
            with open(p, encoding="utf-8") as fh:
                n = len(re.findall(r'except\("', fh.read()))
            result.setdefault("excepts", {})[f] = n
            excepts = max(excepts, n)
    result["excepts_max"] = excepts
    # world name tables found by reading configs/<world>/ (cp_rev_open)
    tables = []
    for root in roots:
        d = os.path.join(content, root)
        if is_revision_dir(d):
            tables += sorted(rel(content, os.path.join(d, e)) for e in os.listdir(d)
                             if e.endswith(".names"))
    result["world_tables_by_readdir"] = tables
    return result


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


def inventory(content, worlds, detail_dir=None):
    cache = {}
    for w in worlds:
        print("== %s" % w)
        s = script_inventory(content, w)
        print("  scripts.sources: %d folder line(s) %s, %d arrow line(s), %d file line(s), "
              "%d comment line(s)" % (s["lines_dir"], s["dirs"], s["lines_arrow"],
                                      s["lines_file"], s["lines_comment"]))
        print("    expands to %d .rs2, %d .constant, %d .dbtable (one line each: %d)"
              % (len(s["rs2"]), len(s["constant"]), len(s["dbtable"]),
                 len(s["rs2"]) + len(s["constant"]) + len(s["dbtable"])))
        samples = {}
        c = config_inventory(content, w, cache, samples)
        print("  [sources] configs: %d root(s) %s" % (len(c["roots"]), c["roots"]))
        print("    record files found: %d (%s)" % (
            sum(c["files_per_root"].values()),
            ", ".join("%s %d" % (r, n) for r, n in c["files_per_root"].items())))
        tot = {"multi": 0, "twice": 0, "dflt": 0, "whole": 0, "equal": 0}
        for t, info in c["types"].items():
            tot["multi"] += info["records_multi"]
            tot["twice"] += info["keys_twice"]
            tot["dflt"] += info["keys_over_default"]
            tot["equal"] += info["keys_equal"]
            tot["whole"] += info["world_restates_export"]
            print("    %-10s %4d file(s) %s; records in >1 file %d; world restates export %d; "
                  "keys stated twice with a different value %d, the same value %d, over a `default` %d %s"
                  % (t, info["files"], info["by_kind"], info["records_multi"],
                     info["world_restates_export"], info["keys_twice"], info["keys_equal"],
                     info["keys_over_default"], info["pairs"]))
        print("    TOTAL records from >1 file %d; world restates export %d; keys twice: different "
              "value %d, same value %d, over a `default` %d; except() names %d %s"
              % (tot["multi"], tot["whole"], tot["twice"], tot["equal"], tot["dflt"], c["excepts_max"],
                 c.get("excepts", {})))
        for pair, lines in sorted(samples.items()):
            for l in lines:
                print("      e.g. %s: %s" % (pair, l))
        print("    world name tables found by reading a folder: %d" % len(c["world_tables_by_readdir"]))
        sp = spawn_inventory(content, w, s)
        print("  [sources] spawns: %d root(s) %s -> %d .spawn file(s); spawn arrow lines %d"
              % (len(sp["roots"]), sp["per_root"], len(sp["files"]), sp["arrows"]))
        if detail_dir:
            os.makedirs(detail_dir, exist_ok=True)
            with open(os.path.join(detail_dir, "%s.scripts" % w), "w") as f:
                f.write("\n".join(s["rs2"] + s["constant"] + s["dbtable"]) + "\n")
            with open(os.path.join(detail_dir, "%s.configs" % w), "w") as f:
                for t, info in c["types"].items():
                    f.write("\n".join(info["paths"]) + "\n")
            with open(os.path.join(detail_dir, "%s.spawns" % w), "w") as f:
                f.write("\n".join(sp["files"]) + "\n")


# --------------------------------------------------------------------------
# overrides: what a world changes in files it does not own (the owner's
# ruling of 2026-12-14: a config pack file is an asset; a world that changes
# any record of a base file names its own full copy of that file)
# --------------------------------------------------------------------------

def own_prefixes(world, own_worlds):
    return tuple("%s/%s/" % (d, w) for w in own_worlds for d in ("configs", "server/scripts"))


def overrides(content, world, own_worlds, cache):
    c = config_inventory(content, world, cache)
    own = own_prefixes(world, own_worlds)
    print("== %s (own folders: %s)" % (world, ", ".join(p.rstrip("/") for p in own)))
    # what a config pack file is on disk today
    classes = {}
    for t, info in c["types"].items():
        for p in info["paths"]:
            if p.startswith(own):
                k = "world's own"
            elif p.startswith("configs/"):
                k = "revision export (configs/<rev>/)"
            else:
                k = "server sections (server/scripts/<other>/)"
            full = os.path.join(content, p)
            recs = cache.get(full)
            if recs is None:
                recs = cache[full] = parse_records(full)
            e = classes.setdefault(k, [0, 0, 0])
            e[0] += 1
            e[1] += len(recs)
            e[2] += os.path.getsize(full)
    for k, (n, r, b) in sorted(classes.items()):
        print("  %-44s %5d file(s) %8d record block(s) %8.1f MB" % (k, n, r, b / 1e6))
    touched = {}  # base file -> [records, keys restated, keys added, bytes, records in file]
    new_records = 0
    new_files = set()
    for t, info in c["types"].items():
        files = [(p, cache[os.path.join(content, p)]) for p in info["paths"]]
        base_names = {}
        for p, recs in files:
            if not p.startswith(own):
                for name in recs:
                    base_names.setdefault(name, []).append((p, recs[name]))
        for p, recs in files:
            if not p.startswith(own):
                continue
            for name, keys in recs.items():
                if name not in base_names:
                    new_records += 1
                    new_files.add(p)
                    continue
                stated = set()
                for bp, bkeys in base_names[name]:
                    stated |= set(bkeys)
                for bp, bkeys in base_names[name]:
                    e = touched.setdefault(bp, [set(), 0, 0])
                    e[0].add(name)
                    e[1] += len(set(keys) & set(bkeys))
                e = touched[base_names[name][-1][0]]
                e[2] += len(set(keys) - stated)
    print("  records new to the world (in no base file): %d, in %d own file(s)"
          % (new_records, len(new_files)))
    total = 0
    for bp in sorted(touched):
        recs, restated, added = touched[bp]
        size = os.path.getsize(os.path.join(content, bp))
        n = len(cache[os.path.join(content, bp)])
        total += size
        print("  base file changed: %s (%d record(s), %.2f MB): %d record(s) of it changed by the "
              "world, %d key(s) restated, %d key(s) added: %s"
              % (bp, n, size / 1e6, len(recs), restated, added, " ".join(sorted(recs)[:6])
                 + (" ..." if len(recs) > 6 else "")))
    print("  => %d base file(s) the world would re-author whole, %.2f MB of copies"
          % (len(touched), total / 1e6))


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
    c = config_inventory(content, world, {}, None, parse=False)
    sp = spawn_inventory(content, world, s)
    out = {"script.packsources": s["rs2"] + s["constant"], "spawn.packsources": sp["files"]}
    for t in RECORD_LISTS:
        out["%s.packsources" % t] = c["types"].get(t, {}).get("paths", [])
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


# --------------------------------------------------------------------------
# organize: where each record of a revision's export would live if records
# were authored whole in area/feature files (LostCity's layout) and the export
# kept only the records nobody organized (its `_unpack`)
# --------------------------------------------------------------------------

def organize(content, rev, out=None):
    """Per type: the export's records by where their other statements are."""
    c = config_inventory(content, rev, {}, None, parse=False)
    rows = []
    detail = []
    for t, info in sorted(c["types"].items()):
        paths = info["paths"]
        export = paths[0]
        if not export.startswith("configs/"):
            continue
        ex = parse_records(os.path.join(content, export))
        files = {}
        for p in paths[1:]:
            files[p] = parse_records(os.path.join(content, p))
        stated = {}
        for p, recs in files.items():
            for name in recs:
                stated.setdefault(name, []).append(p)
        k = {"none": 0, "one_authored": 0, "one_authored_plus_generated": 0, "several_authored": 0,
             "generated_only": 0}
        new_records = 0
        for name in ex:
            where = stated.get(name, [])
            gen = [p for p in where if ".generated." in p or os.path.basename(p).startswith("examine.")]
            auth = [p for p in where if p not in gen]
            if not where:
                k["none"] += 1
            elif len(auth) == 1 and not gen:
                k["one_authored"] += 1
            elif len(auth) == 1:
                k["one_authored_plus_generated"] += 1
            elif len(auth) > 1:
                k["several_authored"] += 1
                if out is not None and len(detail) < 400:
                    detail.append("%s [%s]: %s" % (t, name, " ".join(auth)))
            else:
                k["generated_only"] += 1
        for name in stated:
            if name not in ex:
                new_records += 1
        gen_files = [p for p in files if ".generated." in p or os.path.basename(p).startswith("examine.")]
        rows.append((t, len(ex), os.path.getsize(os.path.join(content, export)), k, new_records,
                     len(files) - len(gen_files), len(gen_files)))
    print("type        export  MB    none(_unpack)  1 authored  1 auth+gen  several auth  gen only  "
          "server-only  feature files  generated files")
    tot = [0] * 8
    for t, n, size, k, new, nf, ng in rows:
        print("%-10s %7d %5.1f %14d %11d %11d %13d %9d %12d %14d %16d"
              % (t, n, size / 1e6, k["none"], k["one_authored"], k["one_authored_plus_generated"],
                 k["several_authored"], k["generated_only"], new, nf, ng))
        for i, v in enumerate([n, k["none"], k["one_authored"], k["one_authored_plus_generated"],
                               k["several_authored"], k["generated_only"], new, nf]):
            tot[i] += v
    print("TOTAL      %7d       %14d %11d %11d %13d %9d %12d %14d" % tuple(tot))
    if out is not None:
        with open(out, "w") as f:
            f.write("\n".join(detail) + "\n")


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = parser.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("inventory")
    p.add_argument("--content", required=True)
    p.add_argument("--detail", help="write each world's expanded lists into this folder")
    p.add_argument("worlds", nargs="*")
    p = sub.add_parser("overrides")
    p.add_argument("--content", required=True)
    p = sub.add_parser("organize")
    p.add_argument("--content", required=True)
    p.add_argument("--rev", default="osrs243")
    p.add_argument("--detail")
    p = sub.add_parser("convert")
    p.add_argument("--content", required=True)
    p.add_argument("--only", action="append", choices=LISTS)
    p.add_argument("worlds", nargs="*")
    p = sub.add_parser("check")
    p.add_argument("--content", required=True)
    p.add_argument("--only", action="append", choices=LISTS)
    p.add_argument("worlds", nargs="*")
    args = parser.parse_args(argv)
    if args.cmd == "organize":
        organize(args.content, args.rev, args.detail)
        return 0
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
    if args.cmd == "overrides":
        cache = {}
        overrides(args.content, "torirs", ["torirs"], cache)
        overrides(args.content, "torirs_extras", ["torirs_extras"], cache)
        overrides(args.content, "torirs_extras", ["torirs", "torirs_extras"], cache)
        return 0
    worlds = args.worlds or ["osrs1", "osrs243", "torirs", "torirs_extras"]
    inventory(args.content, worlds, args.detail)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
