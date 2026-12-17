"""Where organize and unpack put a revision's record files: the one place.

A record's home is `scripts/<area or feature folder>/<rev>/<home file>`
(content_layout.home), its home file `<stem>.<type>`; a record no home states
is in the raw dump, `scripts/_unpack/<rev>/all.<type>` (content_layout.unpack_dir;
docs/ORGANIZE.md, docs/UNPACK.md). Every tool that chooses or reads apart such a
path calls these (tools/organize_apply.py, organize_unpack.py,
organize_records.py); the C twin is cp_unpack.h's cp_layout_*, over
rscache_treehome.h. Both are content_layout's paths: a layout move changes
content_layout and its C twin, nothing else.

An EXISTING file is never found here: it is the file a list names
(pack/<world>/<type>.packsources). These compose the path of a NEW one.
"""

import content_layout

UNPACK = content_layout.UNPACK


def dump_dir(rev):
    """The revision's raw dump's folder, with its trailing `/`."""
    return content_layout.unpack_dir(rev) + "/"


def dump_path(rev, t):
    """The revision's raw dump of type `t`."""
    return dump_dir(rev) + "all.%s" % t


def home_file(stem, t):
    """A home file's name inside its folder: `<stem>.<t>`."""
    return "%s.%s" % (stem, t)


def home_path(rev, folder, hfile):
    """A home's path from the content root: `folder` the area or feature
    (`areas/area_town`), `hfile` a home file (home_file)."""
    return content_layout.home(folder, rev, hfile)


def split_home(rev, path):
    """(folder, home file) of a home path home_path wrote, or None for a path
    that is not one (not a feature's file of the revision)."""
    got = content_layout.split(path, [rev])
    if got is None:
        return None
    return got[0], got[2]
