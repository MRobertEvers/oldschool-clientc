"""A world's files, found by its lists: how a tool finds an EXISTING content file.

A path means nothing to the packer, the compiler or the servers: each world's
pack/<world>/<kind>.packsources names every file it builds (one path from the
content root per line; spawn.packsources in load order), and its revconfig inis
say the rest (pack/<world>/pack_revconfig_<world>.ini `[sources] rev`, where
sscompile's output for the world lives). A tool that reads a world's files
follows these, so it reads the same files on any layout of the tree. A tool
that must CHOOSE a path for a new file asks tools/content_layout.py.

    worlds(content)                     the folders of pack/
    listed(content, world, kind)        the lines of pack/<world>/<kind>.packsources
    files(content, world=None, exts=()) every file a world's lists (or every
                                        world's) name, each once
    find(content, world, spec)          the ONE file of the world's lists that
                                        `spec` names: its file name, after the
                                        folders it is in, in any order
                                        ("quests/quest_demon/delrith.rs2")
    ini(content, world, which="pack")   {section: {key: value}} of a revconfig
    revision(content, world)            `[sources] rev` of the pack revconfig
    scripts_out(content, world)         sscompile's output folder for the world,
                                        from the content root (`[sources] scripts`)
"""

import functools
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402

COMMENT = ("//", ";", "#")


def worlds(content):
    """Every world of the tree: the folders of pack/."""
    return content_layout.worlds(content)


def kinds(content, world):
    """The kinds of list a world has (`script`, `spawn`, `npc`, ...), sorted."""
    d = os.path.join(content, "pack", world)
    return sorted(f[:-len(".packsources")] for f in os.listdir(d) if f.endswith(".packsources"))


@functools.lru_cache(maxsize=None)
def _listed(content, world, kind):
    path = os.path.join(content, "pack", world, kind + ".packsources")
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            s = line.strip()
            if s and not s.startswith(COMMENT):
                out.append(s)
    return tuple(out)


def listed(content, world, kind):
    """The files pack/<world>/<kind>.packsources names, in list order (paths
    from the content root). A missing list stops the caller."""
    return list(_listed(os.path.abspath(content), world, kind))


def files(content, world=None, exts=()):
    """Every file the world's lists name (every world's when `world` is None),
    each once, in list order; `exts` keeps only names ending so."""
    out = {}
    for w in ([world] if world else worlds(content)):
        for k in kinds(content, w):
            for p in _listed(os.path.abspath(content), w, k):
                if not exts or p.endswith(tuple(exts)):
                    out.setdefault(p, None)
    return list(out)


def matches(path, spec):
    """Whether list path `path` is the file `spec` names: the same file name,
    and every folder of `spec` one of the path's folders."""
    want = spec.split("/")
    have = path.split("/")
    if have[-1] != want[-1]:
        return False
    folders = set(have[:-1])
    return all(d in folders for d in want[:-1])


def find_all(content, world, spec):
    """Every file of the world's lists (every world's when None) `spec` names."""
    return [p for p in files(content, world) if matches(p, spec)]


def find(content, world, spec):
    """The one file of the world's lists `spec` names (see matches()). None
    named, or two, stops the caller: name more of its folders."""
    found = find_all(content, world, spec)
    if len(found) != 1:
        raise LookupError("%s: %s in the lists of %s" % (
            spec, "names no file" if not found else "names %d files (%s)" % (len(found), ", ".join(found)),
            world or "every world"))
    return found[0]


def path(content, world, spec):
    """find(), joined to the content root."""
    return os.path.join(content, find(content, world, spec))


@functools.lru_cache(maxsize=None)
def _ini(path):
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
                out.setdefault(section, {})
                continue
            if section is not None and "=" in s:
                k, v = s.split("=", 1)
                out[section][k.strip()] = v.split(";")[0].strip()
    return out


def ini(content, world, which="pack"):
    """{section: {key: value}} of pack/<world>/<which>_revconfig_<world>.ini
    (no includes followed)."""
    return _ini(os.path.abspath(os.path.join(content, "pack", world, "%s_revconfig_%s.ini" % (which, world))))


def revision(content, world):
    """The revision profile a world is read and written under (`[sources] rev`)."""
    rev = ini(content, world).get("sources", {}).get("rev")
    assert rev, "pack/%s/pack_revconfig_%s.ini states no [sources] rev" % (world, world)
    return rev


def scripts_out(content, world):
    """sscompile's output folder for the world, from the content root: the pack
    revconfig's `[sources] scripts` (a path from the ini's folder)."""
    out = ini(content, world).get("sources", {}).get("scripts")
    assert out, "pack/%s/pack_revconfig_%s.ini states no [sources] scripts" % (world, world)
    full = os.path.normpath(os.path.join(os.path.abspath(content), "pack", world, out))
    return os.path.relpath(full, os.path.abspath(content)).replace(os.sep, "/")
