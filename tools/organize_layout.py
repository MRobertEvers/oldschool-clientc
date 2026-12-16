"""Where organize and unpack put a revision's record files: the one place.

A record's home is `server/scripts/<rev>/<area or feature folder>/<home file>`,
its home file `configs/<stem>.<type>`; a record no home states is in the raw
dump, `server/scripts/<rev>/_unpack/all.<type>` (docs/ORGANIZE.md,
docs/UNPACK.md). Every tool that chooses or reads apart such a path calls these
(tools/organize_apply.py, organize_unpack.py, organize_records.py); the C twin
is cp_unpack.h's cp_layout_*. A layout move changes these functions and the
C twin, nothing else.
"""

UNPACK = "_unpack"


def rev_root(rev):
    """The folder a revision's homes and dump are under, from the content root."""
    return "server/scripts/%s/" % rev


def dump_path(rev, t):
    """The revision's raw dump of type `t`."""
    return rev_root(rev) + "%s/all.%s" % (UNPACK, t)


def home_file(stem, t):
    """A home file's path inside its folder: `configs/<stem>.<t>`."""
    return "configs/%s.%s" % (stem, t)


def home_path(rev, folder, hfile):
    """A home's path from the content root: `folder` under the revision's
    root (`areas/area_town`), `hfile` a home file (home_file)."""
    return rev_root(rev) + folder + "/" + hfile


def split_home(rev, path):
    """(folder, home file) of a home path home_path wrote, or None for a path
    that is not one (not under the revision's root, or no `/configs/`)."""
    root = rev_root(rev)
    if not path.startswith(root) or "/configs/" not in path[len(root):]:
        return None
    folder, rel = path[len(root):].split("/configs/", 1)
    return folder, "configs/" + rel
