"""The quest gate's world's files, as the world's lists name them.

A quest gate plays the tree's own world (meta.ini `[cache] rev_name`: osrs243).
Every file of it that a tool here reads is found through that world's lists,
pack/<world>/<kind>.packsources (one path from the content root per line), never
by walking a folder: a file no list names is not the world's, wherever it is.
A path for a NEW file comes from tools/content_layout.py; the script pack's
place from the world's pack revconfig (tools/server_scripts_stale.py).

Paths here are relative to the content root, as the lists spell them.
"""

import functools
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
REPO = os.path.dirname(TOOLS)
if TOOLS not in sys.path:
    sys.path.append(TOOLS)
import content_layout  # noqa: E402  (tools/content_layout.py)
import home_blocks  # noqa: E402  (tools/home_blocks.py: the list reader)
import server_scripts_stale  # noqa: E402  (tools/server_scripts_stale.py: the script pack's place)

CONTENT = os.path.join(REPO, "OSRS-Content", "osrs-content")
CONTENT_REPO = os.path.dirname(CONTENT)


def world(content=CONTENT):
    """The tree's own world (osrs243)."""
    return server_scripts_stale.tree_world(content)


def listed(kind, content=CONTENT, exts=None, world_name=None):
    """The paths pack/<world>/<kind>.packsources names, in list order, those
    ending in one of `exts` when given. spawn.packsources is in load order."""
    paths = home_blocks.listed(content, world_name or world(content), kind)
    if exts:
        paths = [p for p in paths if p.endswith(tuple(exts))]
    return paths


def scripts(content=CONTENT, exts=(".rs2",)):
    """The world's script list's files of the given kinds (.rs2, .constant)."""
    return listed("script", content, exts)


def in_feature(rel, feature):
    """Is `rel` one of feature `feature`'s files (`quests/quest_cook`)? The
    feature's folder is a whole segment run of the path on either layout
    (scripts/<feature>/<world>/... as content_layout.home spells it)."""
    return ("/%s/" % feature.strip("/")) in ("/" + rel)


def feature_of(rel, content=CONTENT):
    """The feature a listed path belongs to (content_layout.split), else its
    folder: what a report groups it under."""
    got = content_layout.split(rel, content_layout.worlds(content))
    return got[0] if got else os.path.dirname(rel)


def name_in_feature(rel, feature, content=CONTENT):
    """`rel`'s path inside feature `feature` with the world folder left out
    (`sub/x.rs2` for scripts/quests/quest_cook/osrs243/sub/x.rs2, and for the
    same file where a list names it outside a world folder): the same on
    either layout. `rel` must be one of the feature's files (in_feature)."""
    assert in_feature(rel, feature)
    feature = feature.strip("/")
    got = content_layout.split(rel, content_layout.worlds(content))
    if got and (got[0] == feature or got[0].startswith(feature + "/")):
        return "/".join(p for p in (got[0][len(feature) + 1:], got[2]) if p)
    return ("/" + rel).split("/%s/" % feature, 1)[1]


def find(name, kind="script", content=CONTENT):
    """The one listed path ending in `/name` (a basename, or a tail such as
    `quests/quest_cheat.rs2`); None when no line or several do."""
    tail = "/" + name.lstrip("/")
    hits = [p for p in listed(kind, content) if ("/" + p).endswith(tail)]
    return hits[0] if len(hits) == 1 else None


def evidence(*parts, content=CONTENT, world_name=None):
    """A path under the world's selftest evidence (selftest/<world>/...)."""
    return os.path.join(content, content_layout.EVIDENCE, world_name or world(content), *parts)


def script_pack(content=CONTENT, world_name=None):
    """The world's compiled script pack folder (its pack revconfig's
    `[sources] scripts`)."""
    return str(server_scripts_stale.world_scripts_dir(content, world_name or world(content)))

@functools.lru_cache(maxsize=None)
def _commit_paths(repo, commit):
    out = subprocess.run(["git", "-C", repo, "ls-tree", "-r", "--name-only", "-z", commit],
                         stdout=subprocess.PIPE, check=True).stdout
    return tuple(p for p in out.decode("utf-8", "replace").split("\0") if p)


def committed_evidence(commit, *parts, repo=CONTENT_REPO):
    """The text of an evidence file (`"quests", "quest_cook", "play", "ledger.tsv"`)
    as content commit `commit` held it. No list names a ledger, and the folder
    that kept the evidence is the commit's own layout's (the evidence has moved
    with the tree), so the file is the ONE path of that commit that ends in
    /<parts>; none or several stop the caller. A test pinned to a commit reads
    the same bytes on any layout of today's tree."""
    tail = "/" + "/".join(parts)
    hits = [p for p in _commit_paths(repo, commit) if ("/" + p).endswith(tail)]
    assert hits, "%s: no file of content commit %s ends in %s" % (repo, commit, tail)
    assert len(hits) == 1, "%s: content commit %s has %d files ending in %s: %s" % (
        repo, commit, len(hits), tail, hits)
    return subprocess.run(["git", "-C", repo, "show", "%s:%s" % (commit, hits[0])],
                          stdout=subprocess.PIPE, check=True).stdout.decode("utf-8")
