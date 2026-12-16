"""Where a file of the content tree goes, for a person to find it.

The owner's layout (2026-12-15): area, then world.

    scripts/<feature path>/<world>/<file>       a feature's server scripts, constants,
                                                spawns and records of one world, together
    scripts/_unpack/<rev>/all.<type>            `cachepack unpack`'s working dump (never
                                                committed, named by no list)
    clientscripts/<world>/<name>.cs2            clientscripts
    selftest/<world>/...                        the screenshot evidence (ledgers; the images
                                                are the OSRS-Content-Shots repository's)
    build/scripts/<world>/, build/serverpack/   build outputs, ignored

    home("areas/area_lumbridge", "osrs243", "hans.rs2")
        -> "scripts/areas/area_lumbridge/osrs243/hans.rs2"

A path means nothing to the packer, the compiler or the servers: each world's
pack/<world>/*.packsources names every file it builds. These functions are the
ONE place a tool that must CHOOSE a path for a new file, or show a person which
feature a file belongs to, takes the answer from. The C twin is
3rd/rscache/src/rscache_treehome.h; 3rd/rscache/test/treehome_cases.tsv holds the
two to one table (tools/test_content_layout.py, test_treehome.c): a change here is
a change there.
"""

import os
import re

SCRIPTS = "scripts"
CLIENTSCRIPTS = "clientscripts"
EVIDENCE = "selftest"
UNPACK = "_unpack"
BUILD_SCRIPTS = "build/scripts"
BUILD_SERVERPACK = "build/serverpack"


def worlds(content):
    """Every world of the tree: the folders of pack/."""
    pack = os.path.join(content, "pack")
    return sorted(d for d in os.listdir(pack) if os.path.isdir(os.path.join(pack, d)))


def _assert_folder_name(world):
    """A world or revision: one folder name."""
    assert world, world
    assert "/" not in world, world


def _assert_name(name):
    """A file name below a folder: may name subfolders, never absolute."""
    assert name, name
    assert not name.startswith("/"), name


def folder(feature, world):
    """The folder of one world's files of a feature."""
    assert feature, feature
    assert not feature.startswith("/"), feature
    assert not feature.endswith("/"), feature
    _assert_folder_name(world)
    return "%s/%s/%s" % (SCRIPTS, feature, world)


def home(feature, world, name):
    """The path, from the content root, of file `name` (which may name a
    subfolder: `player/gear/charges.dbrow`) of a feature in a world."""
    _assert_name(name)
    return "%s/%s" % (folder(feature, world), name)


def split(path, world_names):
    """`home()` undone: (feature, world, name), or None for a path that is not
    a feature's. `world_names` are the tree's worlds: the first folder named
    for one ends the feature path."""
    parts = path.split("/")
    if parts[0] != SCRIPTS or parts[1:2] == [UNPACK]:
        return None
    for i in range(2, len(parts) - 1):
        if parts[i] in world_names:
            return "/".join(parts[1:i]), parts[i], "/".join(parts[i + 1:])
    return None


def unpack_dir(rev):
    """The working dump of a revision's cache."""
    _assert_folder_name(rev)
    return "%s/%s/%s" % (SCRIPTS, UNPACK, rev)


def clientscript(world, name):
    _assert_folder_name(world)
    _assert_name(name)
    return "%s/%s/%s" % (CLIENTSCRIPTS, world, name)


def build_scripts(world):
    """sscompile's output for a world (script.dat, scripts.pack, its state)."""
    _assert_folder_name(world)
    return "%s/%s" % (BUILD_SCRIPTS, world)


def evidence(world):
    """A world's selftest ledgers."""
    _assert_folder_name(world)
    return "%s/%s" % (EVIDENCE, world)


def server_pack():
    """The server pack's place (cachepack's default server output)."""
    return BUILD_SERVERPACK


_DUMP = re.compile(r"^%s/%s/[^/]+/" % (SCRIPTS, UNPACK))


def is_dump(path):
    return bool(_DUMP.match(path))
