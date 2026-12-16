#!/usr/bin/env python3
"""Make a revconfig (the code says world) with no hand edits, and list them.

    python3 tools/revconfig_new.py new <name> --revision osrs243 [--wide <types>|none] [--dry-run]
    python3 tools/revconfig_new.py new-from <name> --from <world> [--dry-run]
    python3 tools/revconfig_new.py list
    python3 tools/revconfig_new.py check-name <name>

A world is a folder `OSRS-Content/osrs-content/pack/<name>/` (docs/PACK_REVCONFIG.md,
"Creating a world") and its client revconfig, revconfig/<name>/. Every file of
pack/<name>/ is hand-kept source from the moment it is made: nothing
regenerates it or derives its lines.

`new` makes one over a revision's cache: the revision's lists and id tables,
then the generator (tools/pack_revconfig_init.py) runs ONCE to write the
world's pack files and revconfigs. `new-from` makes pack/<name>/ from every
file of pack/<src>/, each with the world's own name where the file names it
(its revconfig file names, header lines, scripts place and client revconfig
path), byte for byte otherwise (the owner's ruling: there is no linked form),
so the new world builds the same content files until it is edited; it runs no
generator. A run that fails removes everything it made; `--dry-run` prints
what would be made and changes nothing.

Two helpers the makefile's world targets read (src/makefile, "Any world"):

    python3 tools/revconfig_new.py worlds --content <tree>
        the worlds under pack/, labelled revisions (osrs<n>) left out
    python3 tools/revconfig_new.py make-args <world> scripts --content <tree>
        sscompile's arguments for the world: its own folder. Nothing derives
        generator arguments for an existing world (its pack files are hand-kept).

`check_name(name, content, repo)` is the name rule, importable: it returns
None or the reason the name is refused (the editor's live validation).
"""

import argparse
import configparser
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402  (a new world's scripts place)
import name_ids  # noqa: E402
import pack_revconfig_init as init  # noqa: E402  (the new-world generator)
import world_lists  # noqa: E402

TOOLS = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(TOOLS)
DEFAULT_CONTENT = os.path.join(REPO, "OSRS-Content", "osrs-content")

# A labelled revision: Jagex's cache, byte for byte (docs/PACK_REVCONFIG.md, "A
# labelled revision matches its cache exactly"). The editor reads the same rule.
LABELLED = re.compile(r"^osrs[0-9]+$")
NAME = re.compile(r"^[a-z][a-z0-9_]*$")
NAME_MIN, NAME_MAX = 2, 40
# Names a folder may not take on Windows, whatever its extension.
DEVICES = {"con", "prn", "aux", "nul"} | {"com%d" % i for i in range(1, 10)} \
    | {"lpt%d" % i for i in range(1, 10)}
# Folder names the tree already gives a meaning below a world's folders.
RESERVED = {"build", "tables", "edited"}

# The record types the client holds in 16 bits on osrs243, with the wide set's
# spelling (RSCACHE_WIDE_* order, 3rd/rscache/src/rscache_profile.h).
NARROW = ("loc", "npc", "obj", "seq")
NARROW_LIMIT = 65536
WIDE_ORDER = ("loc", "npc", "obj", "seq", "varp", "varbit", "param")


class Refused(Exception):
    """A request the tool will not carry out, with the reason."""


# ---------------------------------------------------------------- names ----

def is_labelled(name):
    return bool(LABELLED.match(name))


def _children(path):
    try:
        return [e for e in os.listdir(path) if os.path.isdir(os.path.join(path, e))]
    except OSError:
        return []


def _feature_folders(content, out):
    """Every folder below scripts/ (its _unpack dump left out), at any depth,
    into `out` as taken_names keeps them. A world's folder ends a feature path
    (content_layout.split: the first folder named for a world), so a new world
    named like any folder there would split an existing path wrongly."""
    top = os.path.join(content, content_layout.SCRIPTS)
    for dirpath, dirnames, _ in os.walk(top):
        if dirpath == top:
            dirnames[:] = [d for d in dirnames if d != content_layout.UNPACK]
        dirnames.sort()
        for d in dirnames:
            where = os.path.relpath(os.path.join(dirpath, d), content).replace(os.sep, "/")
            out.setdefault(d.lower(), where + "/")


def taken_names(content, repo):
    """{lowercased folder name: where} of every world and asset subfolder a
    new world's name must not repeat: pack/, configs/, clientscripts/,
    selftest/, every `<kind>/` folder (worldmap's three included), every
    folder below scripts/ at any depth (_feature_folders) and revconfig/ in
    this repo."""
    out = {}
    for top in sorted(_children(content)):
        if top.startswith("."):
            continue
        if top == content_layout.SCRIPTS:
            _feature_folders(content, out)
            continue
        tops = [top]
        if top == "worldmap":
            tops = ["worldmap/" + s for s in _children(os.path.join(content, "worldmap"))]
        for t in tops:
            for c in _children(os.path.join(content, t)):
                out.setdefault(c.lower(), "%s/%s/" % (t, c))
    for c in _children(os.path.join(repo, "revconfig")):
        out.setdefault(c.lower(), "revconfig/%s/ (this repository)" % c)
    return out


def check_name(name, content=DEFAULT_CONTENT, repo=REPO):
    """None when `name` may be a new world's, else the reason it may not."""
    if not name:
        return "a name is needed"
    if len(name) < NAME_MIN or len(name) > NAME_MAX:
        return "%d characters: a name is %d to %d" % (len(name), NAME_MIN, NAME_MAX)
    if not ("a" <= name[0] <= "z"):
        return "%r starts with %r: a name starts with a letter a to z" % (name, name[0])
    if not NAME.match(name):
        bad = next(c for c in name if not (c.isdigit() or c == "_" or "a" <= c <= "z"))
        return "%r holds %r: a name is lowercase a to z, digits and _" % (name, bad)
    if is_labelled(name):
        return "%r is osrs<number>, the form of a labelled revision (Jagex's cache)" % name
    if name in DEVICES:
        return "%r is a Windows device name; no folder can take it" % name
    if name in RESERVED:
        return "%r already means something in the tree (%s)" % (name, ", ".join(sorted(RESERVED)))
    where = taken_names(content, repo).get(name.lower())
    if where:
        return "%r is taken: %s exists (names are compared without case)" % (name, where)
    return None


# --------------------------------------------------------- world reading ----

def _ini(path):
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False,
                                    interpolation=None)
    ini.optionxform = str
    ini.read(path, encoding="latin-1")
    return ini


def tree_rev(content):
    return _ini(os.path.join(content, "meta.ini")).get("cache", "rev_name", fallback=None)


def pack_ini_path(content, world):
    return os.path.join(content, "pack", world, "pack_revconfig_%s.ini" % world)


# A world's lists: one path from the content root per line, naming every file
# it builds (the owner's ruling "Revconfigs spell out EVERY FILE ALWAYS";
# tools/revconfig_lists.py checks them). Hand-kept: the generator writes none.
# The config types (3rd/rscache/tools/cachepack/cp_types.c; revconfig_lists.CONFIG_TYPES).
RECORD_TYPES = ("underlay", "overlay", "idk", "inv", "loc", "enum", "npc", "obj", "param",
                "seq", "spotanim", "varbit", "varp", "varc", "hitsplat", "healthbar",
                "struct", "mapelement", "dbrow", "dbtable")
LISTS = ("script.packsources", "spawn.packsources") + tuple("%s.packsources" % t for t in RECORD_TYPES)
# Every id table a world can hold, pack/<world>/<type>.pack: one per record
# type, the stats and categories, and the script var namespaces.
TABLE_TYPES = RECORD_TYPES + ("stat", "category", "varn", "vars")


def list_paths(content, world, name):
    """The paths of pack/<world>/<name>, in order. A folder or arrow line is the
    old form: Refused, naming the line."""
    path = os.path.join(content, "pack", world, name)
    if not os.path.isfile(path):
        raise Refused("pack/%s/%s: missing (a world has every list, one line per file)" % (world, name))
    out = []
    with open(path, encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = raw.strip()
            if not line or line.startswith(("//", ";", "#")):
                continue
            if " -> " in line or line.endswith("/"):
                raise Refused("pack/%s/%s:%d: \"%s\" is the old form; a world's lists name every file "
                              "(write one list line per file)" % (world, name, n, line))
            out.append(line)
    return out


def list_text(header, paths, ordered=False):
    """A list's text: sorted, or (spawn.packsources: its order is the load
    order) in the given order, each path once."""
    paths = list(dict.fromkeys(paths)) if ordered else sorted(set(paths))
    return (header + "".join(p + "\n" for p in paths)).encode()


def world_layout(content, world):
    """(revision, wide) of a world, from its own pack revconfig: `[sources]
    rev` and `[ids] wide`. Nothing else is consulted, so there is no second
    place to keep in step; a world is made with its pack revconfig."""
    pack_dir = os.path.join(content, "pack", world)
    if not os.path.isdir(pack_dir):
        raise Refused("no world %s: pack/%s/ does not exist" % (world, world))
    if is_labelled(world):
        raise Refused("%s is a labelled revision: its targets are "
                      "torirsserver-scripts and torirsserver-servcache (or "
                      "torirsserver-servcache-world WORLD=%s)" % (world, world))
    ini_path = pack_ini_path(content, world)
    if os.path.isfile(ini_path):
        ini = _ini(ini_path)
        rev = ini.get("sources", "rev", fallback=None) or tree_rev(content)
        wide = ini.get("ids", "wide", fallback="none").strip() or "none"
        return rev, wide
    raise Refused("pack/%s/pack_revconfig_%s.ini: missing (a world is made by tools/revconfig_new.py "
                  "new or new-from, which writes it)" % (world, world))


def worlds(content):
    """Every world of the tree (name_ids.listed_worlds)."""
    return name_ids.listed_worlds(content)


def add_world(content, name):
    """meta.ini's `[worlds] list` with `name` added (sorted), the rest of the
    file as it is. A tree with no list gets one naming the world."""
    path = os.path.join(content, "meta.ini")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    listed = worlds(content)
    if name in listed:
        return
    line = "list = %s" % " ".join(sorted(listed + [name]))
    m = re.search(r"(?m)^\[worlds\][^\[]*?^list\s*=.*$", text)
    if m:
        head = text[:m.start()]
        block = re.sub(r"(?m)^list\s*=.*$", line, text[m.start():m.end()])
        text = head + block + text[m.end():]
    else:
        text = text.rstrip("\n") + "\n\n[worlds]\n" + line + "\n"
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def table_files(content, world):
    """The id tables pack/<world>/<type>.pack the world has, of TABLE_TYPES:
    hand-kept, never generated."""
    return sorted("%s.pack" % t for t in TABLE_TYPES
                  if os.path.isfile(os.path.join(content, "pack", world, "%s.pack" % t)))


def make_args(content, world, what):
    """The derived half of a world target's command (src/makefile): sscompile's
    (`scripts`). A world's pack files are hand-kept, so nothing derives the
    generator's arguments for one (`pack` is refused)."""
    world_layout(content, world)   # a made world, not a labelled revision
    if what == "pack":
        raise Refused("make-args %s pack: gone. A world's pack files are hand-kept "
                      "(pack/%s/); nothing regenerates them or derives the generator's "
                      "arguments for an existing world" % (world, world))
    if what == "scripts":
        # The world's own folder: its index packs and its id tables, which
        # restate every name it packs (docs/PACK_REVCONFIG.md, "One id table
        # per world and type"); nothing of another world's is read.
        return ["--pack", content.replace(os.sep, "/").rstrip("/") + "/pack/" + world]
    raise Refused("make-args: scripts, not %r" % what)


# ------------------------------------------------------------- creating ----

def _read_bytes(path):
    with open(path, "rb") as f:
        return f.read()


def _wide_set(text):
    words = [w for w in re.split(r"[\s,]+", (text or "none").strip()) if w]
    if words in ([], ["none"]):
        return "none"
    if words == ["all"]:
        return "all"
    bad = [w for w in words if w not in WIDE_ORDER]
    if bad:
        raise Refused("--wide %s: not a type with a wide form (%s)" % (bad[0], " ".join(WIDE_ORDER)))
    if len(set(words)) != len(words):
        raise Refused("--wide names a type twice")
    return " ".join(w for w in WIDE_ORDER if w in words)


def client_revconfig_text(src_bytes, src_stem, name, header):
    """A client revconfig named for `name`: `src_bytes` with its leading
    comment block replaced by `header` and `[pack] revconfig` naming
    pack_revconfig_<name>.ini. Line endings stay the source's."""
    nl = b"\r\n" if b"\r\n" in src_bytes else b"\n"
    lines = src_bytes.split(nl)
    start = 0
    while start < len(lines) and (lines[start].startswith(b";") or not lines[start].strip()):
        start += 1
    old = b"revconfig = pack_revconfig_%s.ini" % src_stem.encode()
    body = lines[start:]
    hits = [i for i, l in enumerate(body) if l.strip() == old]
    if len(hits) != 1:
        raise Refused("client revconfig of %s: %d line(s) `%s`, expected one"
                      % (src_stem, len(hits), old.decode()))
    body[hits[0]] = body[hits[0]].replace(old, b"revconfig = pack_revconfig_%s.ini" % name.encode())
    head = [("; " + l if l else ";").rstrip().encode() for l in header.split("\n")]
    return nl.join(head + [b";"] + body)


class Plan:
    """What a run makes: files with their bytes, then (new) the generator."""

    def __init__(self, content, repo, name):
        self.content, self.repo, self.name = content, repo, name
        self.files = []          # (absolute path, bytes, how)
        self.dirs = []           # folders the run creates (removed on failure)
        self.generate = None     # new: kwargs for pack_revconfig_init.generate
        self.command = None      # the same, as a command line
        self.estimate = None     # (files, bytes, from) for the dry run
        self.copy_of = None      # new-from: the source world
        self.renamer = None      # new-from: its bytes -> bytes renamer

    def add(self, root, rel, data, how):
        self.files.append((os.path.join(root, *rel.split("/")), data, how))

    def own_dirs(self):
        """The folders the run creates: the world's pack folder and its client
        revconfig's. Its records, scripts and assets get folders when the
        editor or a person makes a file there."""
        return [os.path.join(self.content, "pack", self.name),
                os.path.join(self.repo, "revconfig", self.name)]


def _generate_kwargs(content, repo, name, rev, wide, base):
    return dict(content=content, out_name=name, base=base,
                scripts=os.path.join(content, *content_layout.build_scripts(name).split("/")),
                wire=rev, pure=True,
                client_revconfig=os.path.join(repo, "revconfig", name,
                                              "client_revconfig_%s.ini" % name),
                wide=wide)


def _command(kw):
    cmd = ["python3", "tools/pack_revconfig_init.py", "--content", kw["content"],
           "--name", kw["out_name"], "--pure", "--base", str(kw["base"]), "--wire", kw["wire"]]
    if kw["wide"] != "none":
        cmd += ["--wide", kw["wide"]]
    cmd += ["--client-revconfig", kw["client_revconfig"], "--scripts", kw["scripts"]]
    return " ".join(('"%s"' % a) if " " in a else a for a in cmd)


def _estimate(content, world):
    """(files, bytes) of a world's pack folder today, its lists and notes left out."""
    n = size = 0
    top = os.path.join(content, "pack", world)
    for dirpath, _, names in os.walk(top):
        for f in names:
            if f in LISTS or f.endswith(".md"):
                continue
            n += 1
            size += os.path.getsize(os.path.join(dirpath, f))
    return n, size


def plan_new(content, repo, name, revision, wide="none", base=None):
    problem = check_name(name, content, repo)
    if problem:
        raise Refused(problem)
    rev = tree_rev(content)
    if not is_labelled(revision):
        raise Refused("--revision %s: a revision is osrs<number>; for a world use new-from" % revision)
    if revision != rev:
        # pack_revconfig_init.generate places a world only over the tree's own
        # revision (meta.ini rev_name): its pack files, statements and gamevals.
        raise Refused("--revision %s: the generator builds a world only over the tree's own "
                      "revision, %s (meta.ini [cache] rev_name)" % (revision, rev))
    src_cr = os.path.join(repo, "revconfig", rev, "client_revconfig_%s.ini" % rev)
    src_ui = os.path.join(repo, "revconfig", rev, "client_revconfig_%s_ui.ini" % rev)
    for p in (src_cr, src_ui):
        if not os.path.isfile(p):
            raise Refused("%s: missing (a world's client revconfig is its revision's)" % p)
    wide = _wide_set(wide)
    plan = Plan(content, repo, name)
    # The lists: every file the revision builds, named (its own lists, line
    # for line). A file of the world's enters when the editor makes it.
    for lst in LISTS:
        plan.add(content, "pack/%s/%s" % (name, lst), list_text(
            "// The files the %s world builds (%s): %s's, named one per line when the\n"
            "// world was made (tools/revconfig_new.py new). A file is in no revconfig until\n"
            "// a list names it; the editor adds the line when it makes the file.\n"
            % (name, lst, rev), list_paths(content, rev, lst), ordered=lst == "spawn.packsources"),
                 "new: %s's list" % rev)
    # The id tables: the revision's, every line (a world's table restates
    # every name it packs; docs/PACK_REVCONFIG.md, "One id table per world
    # and type"). A record of the world's own enters with its line.
    for f in table_files(content, rev):
        plan.add(content, "pack/%s/%s" % (name, f), _read_bytes(os.path.join(content, "pack", rev, f)),
                 "from pack/%s/%s" % (rev, f))
    header = ("Client revconfig of the %s world: %s's cache with the world's own records\n"
              "and files over it (pack/%s; made by tools/revconfig_new.py new).\n\n"
              "Every section below is client_revconfig_%s.ini's, byte for byte, except\n"
              "[pack], which names this world's pack revconfig.\n"
              "tools/check_client_revconfig_twins.py fails the build when they differ\n"
              "anywhere else." % (name, rev, name, rev))
    plan.add(repo, "revconfig/%s/client_revconfig_%s.ini" % (name, name),
             client_revconfig_text(_read_bytes(src_cr), rev, name, header),
             "from revconfig/%s/client_revconfig_%s.ini, [pack] renamed" % (rev, rev))
    plan.add(repo, "revconfig/%s/client_revconfig_%s_ui.ini" % (name, name), _read_bytes(src_ui),
             "from revconfig/%s/client_revconfig_%s_ui.ini" % (rev, rev))
    base = base or os.path.join(repo, "cache.%s" % rev)
    plan.generate = _generate_kwargs(content, repo, name, rev, wide, base)
    plan.command = _command(plan.generate)
    models = [w for w in worlds(content) if not is_labelled(w)
              and os.path.isfile(pack_ini_path(content, w))]
    if models:
        plan.estimate = _estimate(content, models[0]) + (models[0],)
    return plan


def _scripts_line(content, world):
    """The `[sources] scripts` value of a world's pack revconfig, as written
    (relative to pack/<world>/), or None."""
    ini = _ini(pack_ini_path(content, world))
    value = ini.get("sources", "scripts", fallback=None)
    return value.strip() if value else None


def _renamer(content, src, name):
    """bytes -> bytes: a file of pack/<src>/ as the same file of pack/<name>/
    says it. What changes is the world's own name where the file names the
    world: its revconfig and server revconfig file names, the `; The <src> ...`
    header lines, its scripts place (the source's `[sources] scripts`, read,
    becomes content_layout.build_scripts(name)) and its client revconfig's
    path. Every content file keeps its path."""
    s, n = src.encode(), name.encode()
    pairs = [(b"pack_revconfig_%s.ini" % s, b"pack_revconfig_%s.ini" % n),
             (b"server_revconfig_%s.ini" % s, b"server_revconfig_%s.ini" % n),
             (b"; The %s pack revconfig" % s, b"; The %s pack revconfig" % n),
             (b"; The %s server revconfig" % s, b"; The %s server revconfig" % n),
             (b"; The %s world's own pack file" % s, b"; The %s world's own pack file" % n),
             (b"revconfig/%s/client_revconfig_%s.ini" % (s, s),
              b"revconfig/%s/client_revconfig_%s.ini" % (n, n))]
    old_scripts = _scripts_line(content, src)
    place = None
    if old_scripts:
        # Both revconfigs are in pack/<world>/: the new place, from there.
        new_scripts = os.path.relpath(os.path.join(content, *content_layout.build_scripts(name).split("/")),
                                      os.path.join(content, "pack", name)).replace(os.sep, "/")
        # The place where it is a whole path: at the end of a value or before a `/`.
        place = (re.compile(re.escape(old_scripts.encode()) + rb"(?=[/\r\n]|$)"), new_scripts.encode())

    def rename(data):
        for a, b in pairs:
            data = data.replace(a, b)
        if place:
            data = place[0].sub(lambda _m: place[1], data)
        return data
    return rename


def _pack_files(content, world):
    """{path from pack/<world>/: absolute path} of every file of the folder."""
    top = os.path.join(content, "pack", world)
    out = {}
    for dirpath, _, names in os.walk(top):
        for f in names:
            full = os.path.join(dirpath, f)
            out[os.path.relpath(full, top).replace(os.sep, "/")] = full
    return out


def plan_new_from(content, repo, name, src, base=None):
    if is_labelled(src):
        # New from a labelled revision is New on that revision.
        return plan_new(content, repo, name, src, base=base)
    problem = check_name(name, content, repo)
    if problem:
        raise Refused(problem)
    if not os.path.isfile(pack_ini_path(content, src)):
        raise Refused("--from %s: no pack/%s/pack_revconfig_%s.ini" % (src, src, src))
    rev, _wide = world_layout(content, src)
    for p in ("client_revconfig_%s.ini", "client_revconfig_%s_ui.ini"):
        if not os.path.isfile(os.path.join(repo, "revconfig", src, p % src)):
            raise Refused("--from %s: no revconfig/%s/%s" % (src, src, p % src))
    # The lists must be the form every world has (one file per line).
    for lst in LISTS:
        list_paths(content, src, lst)
    plan = Plan(content, repo, name)
    plan.copy_of = src
    plan.renamer = _renamer(content, src, name)
    # Every file of pack/<src>/ (its lists, id tables, pack files, revconfigs,
    # notes), renamed where it names its world: the new world builds the same
    # files, and each is the new world's own from here on.
    for rel, path in sorted(_pack_files(content, src).items()):
        plan.add(content, "pack/%s/%s" % (name, plan.renamer(rel.encode()).decode()),
                 plan.renamer(_read_bytes(path)), "from pack/%s/%s, renamed" % (src, rel))
    header = ("Client revconfig of the %s world, made from the %s world's by\n"
              "tools/revconfig_new.py new-from %s; it names pack_revconfig_%s.ini.\n\n"
              "Every section below is client_revconfig_%s.ini's, byte for byte, except\n"
              "[pack]. tools/check_client_revconfig_twins.py fails the build when they\n"
              "differ anywhere else." % (name, src, src, name, rev))
    plan.add(repo, "revconfig/%s/client_revconfig_%s.ini" % (name, name),
             client_revconfig_text(_read_bytes(os.path.join(repo, "revconfig", src,
                                                            "client_revconfig_%s.ini" % src)),
                                   src, name, header),
             "from revconfig/%s/client_revconfig_%s.ini, [pack] renamed" % (src, src))
    plan.add(repo, "revconfig/%s/client_revconfig_%s_ui.ini" % (name, name),
             _read_bytes(os.path.join(repo, "revconfig", src, "client_revconfig_%s_ui.ini" % src)),
             "from revconfig/%s/client_revconfig_%s_ui.ini" % (src, src))
    # The pack folder's size, for the dry run's sentence (the editor shows it).
    plan.estimate = _estimate(content, src) + (src,)
    return plan


def verify_copy(content, name, src, rename):
    """[problem] of pack/<name>/ against pack/<src>/: every file of the
    source, its path and bytes renamed, must be the new world's file byte for
    byte, and the new world has no other file."""
    problems = []
    a, b = _pack_files(content, src), _pack_files(content, name)
    want = {rename(rel.encode()).decode(): path for rel, path in a.items()}
    for rel in sorted(set(want) - set(b)):
        problems.append("pack/%s/%s has no counterpart pack/%s/%s" % (src, rel, name, rel))
    for rel in sorted(set(b) - set(want)):
        problems.append("pack/%s/%s is not made from anything in pack/%s/" % (name, rel, src))
    for rel in sorted(set(want) & set(b)):
        if _read_bytes(b[rel]) != rename(_read_bytes(want[rel])):
            problems.append("pack/%s/%s differs from pack/%s/'s, renamed" % (name, rel, src))
    return problems


def _remove(path):
    if os.path.isdir(path):
        shutil.rmtree(path)
    elif os.path.exists(path):
        os.remove(path)


def carry_out(plan, inventory=None, out=sys.stdout):
    """Make the plan's files, run the generator once (new), verify (new-from).
    On any failure every folder the run made is removed and the reason raised."""
    for d in plan.own_dirs():
        if os.path.exists(d):
            raise Refused("%s exists already" % d)
    made = []
    try:
        for d in plan.own_dirs():
            os.makedirs(d)
            made.append(d)
        for path, data, _how in plan.files:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(data)
        if plan.generate:
            kw = dict(plan.generate)
            try:
                path, stats = init.generate(kw.pop("content"), kw.pop("out_name"), kw.pop("base"),
                                            inventory=inventory, **kw)
            except init.Gap as gap:
                raise Refused("pack_revconfig_init: design gap: %s" % gap)
            out.write("wrote %s (%d files, once: hand-kept from here on)\n" % (path, stats["files"]))
        if plan.copy_of:
            problems = verify_copy(plan.content, plan.name, plan.copy_of, plan.renamer)
            if problems:
                raise Refused("pack/%s/ is not pack/%s/ renamed: %s"
                              % (plan.name, plan.copy_of, "; ".join(problems[:6])))
            out.write("pack/%s/ holds every file of pack/%s/, renamed, byte for byte\n"
                      % (plan.name, plan.copy_of))
        # The tree's list of worlds names it (meta.ini [worlds] list).
        add_world(plan.content, plan.name)
    except BaseException:
        for d in reversed(made):
            _remove(d)
        raise
    return made


def print_plan(plan, out=sys.stdout):
    out.write("would make the %s world%s (nothing is written: --dry-run)\n"
              % (plan.name, " from %s's files" % plan.copy_of if plan.copy_of else ""))
    for d in plan.own_dirs():
        out.write("  mkdir   %s\n" % d)
    for path, data, how in plan.files:
        out.write("  write   %s  (%d bytes; %s)\n" % (path, len(data), how))
    if plan.command:
        out.write("  run     %s  (once)\n" % plan.command)
    if plan.estimate:
        out.write("  writes  %s (about %d files, %.1f MB, as pack/%s/ today)\n"
                  % (os.path.join(plan.content, "pack", plan.name), plan.estimate[0],
                     plan.estimate[1] / 1e6, plan.estimate[2]))
    if plan.copy_of:
        out.write("  check   pack/%s/ against pack/%s/ renamed, byte for byte\n"
                  % (plan.name, plan.copy_of))


# ----------------------------------------------------------------- list ----

def _table_ids(path):
    """(highest pinned id, unpinned count) of an `id=name` / `name` table."""
    high, loose = -1, 0
    with open(path, encoding="latin-1") as f:
        for raw in f:
            line = raw.split(" //")[0].strip()
            if not line or line.startswith(("//", ";", "#")):
                continue
            k, eq, _ = line.partition("=")
            if eq and k.strip().isdigit():
                high = max(high, int(k))
            elif not eq:
                loose += 1
    return high, loose


def headroom(content, world):
    """{type: (highest client id, its line's tables)} for the narrow types,
    from the world's client config pack: the highest pinned id of
    the type's client tables plus the unpinned names the build numbers after
    it."""
    pack = os.path.join(content, "pack", world, "2_configs.client.pack")
    out = {}
    if not os.path.isfile(pack):
        return out
    with open(pack, encoding="latin-1") as f:
        for raw in f:
            m = re.match(r"^\s*\d+\s*=\s*(\w+)\s*@\s*(.*)$", raw)
            if not m or m.group(1) not in NARROW:
                continue
            high, loose = -1, 0
            for tok in m.group(2).split():
                p = os.path.normpath(os.path.join(content, "pack", world, tok))
                if os.path.isfile(p):
                    h, l_ = _table_ids(p)
                    high, loose = max(high, h), loose + l_
            out[m.group(1)] = high + loose
    return out


def describe(content, repo, world):
    lab = is_labelled(world)
    ini_path = pack_ini_path(content, world)
    rev = world if lab else (world_layout(content, world)[0] if os.path.isdir(
        os.path.join(content, "pack", world)) else "?")
    wide = _ini(ini_path).get("ids", "wide", fallback="none") if os.path.isfile(ini_path) else "?"
    own = []
    for top in sorted(_children(content)):
        if top == content_layout.SCRIPTS:
            continue
        tops = ["worldmap/" + s for s in _children(os.path.join(content, "worldmap"))] \
            if top == "worldmap" else [top]
        for t in tops:
            if os.path.isdir(os.path.join(content, t, world)) and t != "pack":
                own.append("%s/%s/" % (t, world))
    # Its feature folders, scripts/<feature>/<world>/: those its lists name a
    # file in (world_lists; nothing walks scripts/).
    features = set()
    if os.path.isdir(os.path.join(content, "pack", world)):
        names = content_layout.worlds(content)
        for p in world_lists.files(content, world):
            where = content_layout.split(p, names)
            if where and where[1] == world:
                features.add(where[0])
    if features:
        own.append("%s/<feature>/%s/ (%d feature%s)" % (content_layout.SCRIPTS, world, len(features),
                                                         "" if len(features) == 1 else "s"))
    cr = os.path.join(repo, "revconfig", world, "client_revconfig_%s.ini" % world)
    names_pack = False
    if os.path.isfile(cr):
        with open(cr, encoding="utf-8", errors="replace") as f:
            names_pack = ("revconfig = pack_revconfig_%s.ini" % world) in f.read()
    room = headroom(content, world)
    return {"name": world, "revision": rev, "labelled": lab, "own": own,
            "client_revconfig": "yes" if names_pack else ("names another pack" if os.path.isfile(cr)
                                                         else "missing"),
            "wide": wide, "headroom": room}


def print_list(content, repo, out=sys.stdout):
    for w in worlds(content):
        d = describe(content, repo, w)
        out.write("%s  revision %s%s\n" % (d["name"], d["revision"],
                                            "  (labelled revision)" if d["labelled"] else ""))
        out.write("  own folders: %s\n" % (" ".join(d["own"]) or "none"))
        out.write("  client revconfig: %s; [ids] wide = %s\n" % (d["client_revconfig"], d["wide"]))
        wide = d["wide"].split()
        for ty in NARROW:
            if ty in d["headroom"]:
                h = d["headroom"][ty]
                out.write("  %-4s highest id %6d of %d: %6d free%s\n"
                          % (ty, h, NARROW_LIMIT, NARROW_LIMIT - 1 - h,
                             "  (wide)" if ty in wide or "all" in wide else ""))


# ----------------------------------------------------------------- main ----

def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--content", default=DEFAULT_CONTENT, help="the content tree")
    ap.add_argument("--repo", default=REPO, help="the repository holding revconfig/")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("new", help="a world over a revision's cache")
    p.add_argument("name")
    p.add_argument("--revision", required=True)
    p.add_argument("--wide", default="none", help="none, all, or types (loc npc obj seq ...)")
    p.add_argument("--base", help="the revision's cache (default: <repo>/cache.<revision>)")
    p.add_argument("--dry-run", action="store_true")
    p = sub.add_parser("new-from", help="a world made from every file of another world's pack folder, renamed")
    p.add_argument("name")
    p.add_argument("--from", dest="src", required=True)
    p.add_argument("--base", help="the revision's cache (default: <repo>/cache.<revision>)")
    p.add_argument("--dry-run", action="store_true")
    sub.add_parser("list", help="every world, its revision and id headroom")
    p = sub.add_parser("check-name", help="may this name be a new world's")
    p.add_argument("name")
    sub.add_parser("worlds", help="the worlds under pack/ that are not labelled revisions")
    p = sub.add_parser("make-args", help="a world target's derived arguments (src/makefile)")
    p.add_argument("world")
    p.add_argument("what", help="scripts (pack is gone: a world's pack files are hand-kept)")
    args = ap.parse_args(argv)
    content = os.path.abspath(args.content)
    repo = os.path.abspath(args.repo)
    try:
        if args.cmd == "check-name":
            problem = check_name(args.name, content, repo)
            print(problem or "%s: ok" % args.name)
            return 1 if problem else 0
        if args.cmd == "worlds":
            print(" ".join(w for w in worlds(content) if not is_labelled(w)))
            return 0
        if args.cmd == "make-args":
            print(" ".join(make_args(content, args.world, args.what)))
            return 0
        if args.cmd == "list":
            print_list(content, repo)
            return 0
        if args.cmd == "new":
            plan = plan_new(content, repo, args.name, args.revision, args.wide, args.base)
        else:
            plan = plan_new_from(content, repo, args.name, args.src, args.base)
        if args.dry_run:
            print_plan(plan)
            return 0
        carry_out(plan)
        print("made the %s world: build it with make -C src torirsserver-servcache-%s"
              % (args.name, args.name))
        return 0
    except Refused as r:
        print("revconfig_new: %s" % r, file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
