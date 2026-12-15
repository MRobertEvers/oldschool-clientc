#!/usr/bin/env python3
"""Make a revconfig (the code says world) with no hand edits, and list them.

    python3 tools/revconfig_new.py new <name> --revision osrs243 [--wide <types>|none] [--dry-run]
    python3 tools/revconfig_new.py new-from <name> --from <world> [--dry-run]
    python3 tools/revconfig_new.py list
    python3 tools/revconfig_new.py check-name <name>

A world is a folder `OSRS-Content/osrs-content/pack/<name>/` and the folders
named after it (docs/PACK_REVCONFIG.md, "Creating a world"). `new` makes one
over a revision's cache; `new-from` COPIES another world's pack files under the
new name (the owner's ruling: there is no linked form), so the new world builds
the same content files until it is edited. Both then run the generator
(tools/pack_revconfig_init.py) to write pack/<name>/, and the result is held to
what `make -C src check-pack-revconfigs` checks. A run that fails removes
everything it made; `--dry-run` prints what would be made and changes nothing.

Two helpers the makefile's world targets read (src/makefile, "Any world"):

    python3 tools/revconfig_new.py worlds --content <tree>
        the worlds under pack/, labelled revisions (osrs<n>) left out
    python3 tools/revconfig_new.py make-args <world> pack|scripts --content <tree>
        the generator's or sscompile's arguments derived from the world's own
        files: its pack revconfig's `[sources] configs` and `rev`

`check_name(name, content, repo)` is the name rule, importable: it returns
None or the reason the name is refused (the editor's live validation).
"""

import argparse
import configparser
import os
import re
import shutil
import sys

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
RESERVED = {"build", "tables", "replaces", "edited"}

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


def taken_names(content, repo):
    """{lowercased folder name: where} of every world and asset subfolder a
    new world's name must not repeat: pack/, configs/, server/scripts/, every
    `<kind>/` folder (worldmap's three included) and revconfig/ in this repo."""
    out = {}
    for top in sorted(_children(content)):
        if top.startswith("."):
            continue
        tops = [top]
        if top == "server":
            tops = ["server/" + s for s in _children(os.path.join(content, "server"))]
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
    old form: Refused, naming the line and the converter."""
    path = os.path.join(content, "pack", world, name)
    if not os.path.isfile(path):
        raise Refused("pack/%s/%s: missing (tools/revconfig_lists.py convert writes it)" % (world, name))
    out = []
    with open(path, encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = raw.strip()
            if not line or line.startswith(("//", ";", "#")):
                continue
            if " -> " in line or line.endswith("/"):
                raise Refused("pack/%s/%s:%d: \"%s\" is the old form; a world's lists name every file "
                              "(run tools/revconfig_lists.py convert)" % (world, name, n, line))
            out.append(line)
    return out


def list_text(header, paths, ordered=False):
    """A list's text: sorted, or (spawn.packsources: its order is the load
    order) in the given order, each path once."""
    paths = list(dict.fromkeys(paths)) if ordered else sorted(set(paths))
    return (header + "".join(p + "\n" for p in paths)).encode()


def world_layout(content, world):
    """(revision, [world config roots], wide) of a world, from its own files.

    The generated pack revconfig says it: `[sources] rev`, the `configs/<x>`
    roots after the revision's own, and `[ids] wide`. Nothing else is
    consulted, so there is no second place to keep in step; a world is made
    with its pack revconfig (this tool runs the generator)."""
    pack_dir = os.path.join(content, "pack", world)
    if not os.path.isdir(pack_dir):
        raise Refused("no world %s: pack/%s/ does not exist" % (world, world))
    if is_labelled(world):
        raise Refused("%s is a labelled revision: its targets are pack-revconfig-%s, "
                      "torirsserver-scripts and torirsserver-servcache (or "
                      "torirsserver-servcache-world WORLD=%s)" % (world, world, world))
    ini_path = pack_ini_path(content, world)
    if os.path.isfile(ini_path):
        ini = _ini(ini_path)
        rev = ini.get("sources", "rev", fallback=None) or tree_rev(content)
        tokens = ini.get("sources", "configs", fallback="").split()
        roots = [t for t in tokens if t.startswith("configs/") and t != "configs/%s" % rev]
        wide = ini.get("ids", "wide", fallback="none").strip() or "none"
        return rev, roots, wide
    raise Refused("pack/%s/pack_revconfig_%s.ini: missing (a world is made by tools/revconfig_new.py "
                  "new or new-from, which writes it)" % (world, world))


def worlds(content):
    """Every world of the tree: meta.ini's `[worlds] list` (docs/PACK_REVCONFIG.md,
    "One id table per world and type"), sorted. Nothing walks pack/."""
    ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False)
    ini.read(os.path.join(content, "meta.ini"))
    return sorted(ini.get("worlds", "list", fallback="").split())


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
    """The derived half of a world target's command (src/makefile)."""
    rev, roots, wide = world_layout(content, world)
    if what == "pack":
        out = ["--wire", rev]
        for r in roots:
            out += ["--world-client", r]
        if wide != "none":
            out += ["--wide", wide]
        return out
    if what == "scripts":
        # The world's own folder: its index packs and its id tables, which
        # restate every name it packs (docs/PACK_REVCONFIG.md, "One id table
        # per world and type"); nothing of another world's is read.
        return ["--pack", content.replace(os.sep, "/").rstrip("/") + "/pack/" + world]
    raise Refused("make-args: pack or scripts, not %r" % what)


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
    """What a run makes: files with their bytes, then the generator."""

    def __init__(self, content, repo, name):
        self.content, self.repo, self.name = content, repo, name
        self.files = []          # (absolute path, bytes, how)
        self.dirs = []           # folders the run creates (removed on failure)
        self.generate = None     # kwargs for pack_revconfig_init.generate
        self.command = None      # the same, as a command line
        self.estimate = None     # (files, bytes, from) for the dry run
        self.copy_of = None      # new-from: the source world

    def add(self, root, rel, data, how):
        self.files.append((os.path.join(root, *rel.split("/")), data, how))

    def own_dirs(self):
        c, n = self.content, self.name
        return [os.path.join(c, "pack", n), os.path.join(c, "configs", n),
                os.path.join(c, "server", "scripts", n), os.path.join(self.repo, "revconfig", n)]


def _generate_kwargs(content, repo, name, rev, roots, wide, base):
    return dict(content=content, out_name=name, base=base, force=True,
                scripts=os.path.join(content, "server", "scripts", "build_%s" % name),
                wire=rev, pure=True,
                client_revconfig=os.path.join(repo, "revconfig", name,
                                              "client_revconfig_%s.ini" % name),
                world_roots=roots, wide=wide)


def _command(kw):
    cmd = ["python3", "tools/pack_revconfig_init.py", "--content", kw["content"],
           "--name", kw["out_name"], "--pure", "--base", str(kw["base"]), "--wire", kw["wire"]]
    for r in kw["world_roots"]:
        cmd += ["--world-client", r]
    if kw["wide"] != "none":
        cmd += ["--wide", kw["wide"]]
    cmd += ["--client-revconfig", kw["client_revconfig"], "--scripts", kw["scripts"], "--force"]
    return " ".join(('"%s"' % a) if " " in a else a for a in cmd)


def _estimate(content, world):
    """(files, bytes) of a world's generated pack folder today."""
    n = size = 0
    top = os.path.join(content, "pack", world)
    for dirpath, _, names in os.walk(top):
        for f in names:
            if f in LISTS or f.endswith(".md"):
                continue
            n += 1
            size += os.path.getsize(os.path.join(dirpath, f))
    return n, size


def _marker(name):
    return ("%s\n" % name).encode()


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
    plan.add(content, "configs/%s/.revision" % name, _marker(name), "new")
    # The id tables: the revision's, every line (a world's table restates
    # every name it packs; docs/PACK_REVCONFIG.md, "One id table per world
    # and type"). A record of the world's own enters with its line.
    for f in table_files(content, rev):
        plan.add(content, "pack/%s/%s" % (name, f), _read_bytes(os.path.join(content, "pack", rev, f)),
                 "copy of pack/%s/%s" % (rev, f))
    plan.add(content, "server/scripts/%s/.revision" % name, _marker(name), "new")
    header = ("Client revconfig of the %s world: %s's cache with the world's own records\n"
              "and files over it (pack/%s; made by tools/revconfig_new.py new).\n\n"
              "Every section below is client_revconfig_%s.ini's, byte for byte, except\n"
              "[pack], which names this world's pack revconfig.\n"
              "tools/check_client_revconfig_twins.py fails the build when they differ\n"
              "anywhere else." % (name, rev, name, rev))
    plan.add(repo, "revconfig/%s/client_revconfig_%s.ini" % (name, name),
             client_revconfig_text(_read_bytes(src_cr), rev, name, header),
             "copy of revconfig/%s/client_revconfig_%s.ini, [pack] renamed" % (rev, rev))
    plan.add(repo, "revconfig/%s/client_revconfig_%s_ui.ini" % (name, name), _read_bytes(src_ui),
             "copy of revconfig/%s/client_revconfig_%s_ui.ini" % (rev, rev))
    base = base or os.path.join(repo, "cache.%s" % rev)
    plan.generate = _generate_kwargs(content, repo, name, rev, ["configs/%s" % name], wide, base)
    plan.command = _command(plan.generate)
    models = [w for w in worlds(content) if not is_labelled(w)
              and os.path.isfile(pack_ini_path(content, w))
              and world_layout(content, w)[1] == ["configs/%s" % w]]
    if models:
        plan.estimate = _estimate(content, models[0]) + (models[0],)
    return plan


# A world's files the generator does not write (hand-written or notes): its
# lists, and its id tables (table_files).
HAND_FILES = LISTS


def _renamer(src, name):
    """bytes -> bytes: a generated file of pack/<src>/ as the same file of
    pack/<name>/ says it. What changes is the world's own name where it names
    the world (its revconfig files, its scripts build folder); every content
    file keeps its path."""
    pairs = [(b"pack_revconfig_%s.ini" % src.encode(), b"pack_revconfig_%s.ini" % name.encode()),
             (b"server_revconfig_%s.ini" % src.encode(), b"server_revconfig_%s.ini" % name.encode()),
             (b"build_%s/" % src.encode(), b"build_%s/" % name.encode()),
             (b"build_%s\n" % src.encode(), b"build_%s\n" % name.encode()),
             (b"; The %s pack revconfig" % src.encode(), b"; The %s pack revconfig" % name.encode()),
             (b"; The %s server revconfig" % src.encode(), b"; The %s server revconfig" % name.encode()),
             (b"revconfig/%s/client_revconfig_%s.ini" % (src.encode(), src.encode()),
              b"revconfig/%s/client_revconfig_%s.ini" % (name.encode(), name.encode()))]
    def rename(data):
        for a, b in pairs:
            data = data.replace(a, b)
        return data
    return rename


def _with_roots(data, name):
    """The renamed source revconfig with the new world's roots after the
    source's: `configs/<name>` after the last `configs/` root and
    `server/scripts/<name>` at the end of `configs =` (its spawn files are
    named by the spawn.packsources copied beside it)."""
    out = []
    for line in data.split(b"\n"):
        if line.startswith(b"configs = "):
            toks = line[len(b"configs = "):].split()
            last = max(i for i, t in enumerate(toks) if t.startswith(b"configs/"))
            toks.insert(last + 1, b"configs/%s" % name.encode())
            toks.append(b"server/scripts/%s" % name.encode())
            line = b"configs = " + b" ".join(toks)
        out.append(line)
    return b"\n".join(out)


def plan_new_from(content, repo, name, src, base=None):
    if is_labelled(src):
        # New from a labelled revision is New on that revision.
        return plan_new(content, repo, name, src, base=base)
    problem = check_name(name, content, repo)
    if problem:
        raise Refused(problem)
    src_pack = os.path.join(content, "pack", src)
    if not os.path.isfile(pack_ini_path(content, src)):
        raise Refused("--from %s: no pack/%s/pack_revconfig_%s.ini" % (src, src, src))
    rev, roots, wide = world_layout(content, src)
    if not roots:
        raise Refused("--from %s: its [sources] configs names no world root" % src)
    for p in ("client_revconfig_%s.ini", "client_revconfig_%s_ui.ini"):
        if not os.path.isfile(os.path.join(repo, "revconfig", src, p % src)):
            raise Refused("--from %s: no revconfig/%s/%s" % (src, src, p % src))
    plan = Plan(content, repo, name)
    plan.copy_of = src
    # The lists: the source's, every line, so the new world builds the same
    # files; a file of its own enters when the editor makes it there.
    for lst in LISTS:
        plan.add(content, "pack/%s/%s" % (name, lst), list_text(
            "// The files the %s world builds (%s): a copy of pack/%s/%s made by\n"
            "// tools/revconfig_new.py new-from %s. A file is in no revconfig until a\n"
            "// list names it; the editor adds the line when it makes the file.\n"
            % (name, lst, src, lst, src), list_paths(content, src, lst), ordered=lst == "spawn.packsources"),
                 "copy of pack/%s/%s" % (src, lst))
    for f in sorted(os.listdir(src_pack)):
        if f.endswith(".md"):
            plan.add(content, "pack/%s/%s" % (name, f), _read_bytes(os.path.join(src_pack, f)),
                     "copy of pack/%s/%s" % (src, f))
    plan.add(content, "configs/%s/.revision" % name, _marker(name), "new")
    plan.add(content, "server/scripts/%s/.revision" % name, _marker(name), "new")
    # The id tables: the source's, whole (each restates every name the
    # source packs, its own records' included: the copy packs them too).
    for f in table_files(content, src):
        plan.add(content, "pack/%s/%s" % (name, f), _read_bytes(os.path.join(src_pack, f)),
                 "copy of pack/%s/%s" % (src, f))
    header = ("Client revconfig of the %s world: a copy of the %s world's (made by\n"
              "tools/revconfig_new.py new-from %s), naming pack_revconfig_%s.ini.\n\n"
              "Every section below is client_revconfig_%s.ini's, byte for byte, except\n"
              "[pack]. tools/check_client_revconfig_twins.py fails the build when they\n"
              "differ anywhere else." % (name, src, src, name, rev))
    plan.add(repo, "revconfig/%s/client_revconfig_%s.ini" % (name, name),
             client_revconfig_text(_read_bytes(os.path.join(repo, "revconfig", src,
                                                            "client_revconfig_%s.ini" % src)),
                                   src, name, header),
             "copy of revconfig/%s/client_revconfig_%s.ini, [pack] renamed" % (src, src))
    plan.add(repo, "revconfig/%s/client_revconfig_%s_ui.ini" % (name, name),
             _read_bytes(os.path.join(repo, "revconfig", src, "client_revconfig_%s_ui.ini" % src)),
             "copy of revconfig/%s/client_revconfig_%s_ui.ini" % (src, src))
    base = base or os.path.join(repo, "cache.%s" % rev)
    plan.generate = _generate_kwargs(content, repo, name, rev, roots + ["configs/%s" % name],
                                     wide, base)
    plan.command = _command(plan.generate)
    plan.estimate = _estimate(content, src) + (src,)
    plan.renamer = _renamer(src, name)
    return plan


def verify_copy(content, name, src, rename):
    """[problem] of pack/<name>/ against pack/<src>/: every generated file of
    the source, renamed, must be the new world's file, the revconfig with the
    new world's roots added, and the new world has no other file. So the new
    pack names exactly the source's content files."""
    problems = []
    a_top = os.path.join(content, "pack", src)
    b_top = os.path.join(content, "pack", name)

    def files(top):
        out = {}
        for dirpath, _, names in os.walk(top):
            for f in names:
                rel = os.path.relpath(os.path.join(dirpath, f), top).replace(os.sep, "/")
                if rel in HAND_FILES or rel.endswith(".md") or rel in table_files(content, os.path.basename(top)):
                    continue
                out[rel] = os.path.join(dirpath, f)
        return out
    a, b = files(a_top), files(b_top)
    want = {rename(rel.encode()).decode(): path for rel, path in a.items()}
    for rel in sorted(set(want) - set(b)):
        problems.append("pack/%s/%s has no counterpart pack/%s/%s" % (src, rel, name, rel))
    for rel in sorted(set(b) - set(want)):
        problems.append("pack/%s/%s is not a copy of anything in pack/%s/" % (name, rel, src))
    for rel in sorted(set(want) & set(b)):
        expect = rename(_read_bytes(want[rel]))
        if rel == "pack_revconfig_%s.ini" % name:
            expect = _with_roots(expect, name)
        if _read_bytes(b[rel]) != expect:
            problems.append("pack/%s/%s differs from pack/%s/'s copy" % (name, rel, src))
    return problems


def _remove(path):
    if os.path.isdir(path):
        shutil.rmtree(path)
    elif os.path.exists(path):
        os.remove(path)


def carry_out(plan, inventory=None, out=sys.stdout):
    """Make the plan's files, run the generator, verify. On any failure every
    folder the run made is removed and the reason raised."""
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
        sys.path.insert(0, TOOLS)
        import pack_revconfig_init as init  # noqa: E402
        kw = dict(plan.generate)
        try:
            path, stats = init.generate(kw.pop("content"), kw.pop("out_name"), kw.pop("base"),
                                        inventory=inventory, **kw)
        except init.Gap as gap:
            raise Refused("pack_revconfig_init: design gap: %s" % gap)
        out.write("generated %s (%d files)\n" % (path, stats["files"]))
        if plan.copy_of:
            problems = verify_copy(plan.content, plan.name, plan.copy_of, plan.renamer)
            if problems:
                raise Refused("pack/%s/ is not a copy of pack/%s/: %s"
                              % (plan.name, plan.copy_of, "; ".join(problems[:6])))
            out.write("pack/%s/ names exactly the files pack/%s/ names (its own name tables "
                      "and roots added)\n" % (plan.name, plan.copy_of))
        # The check `make check-pack-revconfigs` makes: what is there is what
        # the generator writes.
        kw = dict(plan.generate)
        kw["check"] = True
        _, stats = init.generate(kw.pop("content"), kw.pop("out_name"), kw.pop("base"),
                                 inventory=inventory, **kw)
        if stats["differ"]:
            raise Refused("pack/%s/ fails its own check: %s" % (plan.name, " ".join(stats["differ"])))
        # The tree's list of worlds names it (meta.ini [worlds] list).
        add_world(plan.content, plan.name)
    except BaseException:
        for d in reversed(made):
            _remove(d)
        raise
    return made


def print_plan(plan, out=sys.stdout):
    out.write("would make the %s world%s (nothing is written: --dry-run)\n"
              % (plan.name, " as a copy of %s" % plan.copy_of if plan.copy_of else ""))
    for d in plan.own_dirs():
        out.write("  mkdir   %s\n" % d)
    for path, data, how in plan.files:
        out.write("  write   %s  (%d bytes; %s)\n" % (path, len(data), how))
    out.write("  run     %s\n" % plan.command)
    if plan.estimate:
        out.write("  writes  %s (about %d files, %.1f MB, as pack/%s/ today)\n"
                  % (os.path.join(plan.content, "pack", plan.name), plan.estimate[0],
                     plan.estimate[1] / 1e6, plan.estimate[2]))
    out.write("  check   the pack folder against the generator (check-pack-revconfigs)%s\n"
              % (", and against pack/%s/ renamed" % plan.copy_of if plan.copy_of else ""))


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
    from the world's generated client config pack: the highest pinned id of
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
                if tok.startswith("except("):
                    continue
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
        tops = ["server/scripts"] if top == "server" else (
            ["worldmap/" + s for s in _children(os.path.join(content, "worldmap"))]
            if top == "worldmap" else [top])
        for t in tops:
            if os.path.isdir(os.path.join(content, t, world)) and t != "pack":
                own.append(t)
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
        out.write("  own folders: %s\n" % (" ".join("%s/%s/" % (t, w) for t in d["own"]) or "none"))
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
    p = sub.add_parser("new-from", help="a copy of another world's pack files")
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
    p.add_argument("what", choices=["pack", "scripts"])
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
