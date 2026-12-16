#!/usr/bin/env python3
"""A new revision's own copies of the scripts and spawns it changes.

usage: new_revision_scripts.py [--content DIR] --old REV --new REV PATH...

Authored content is filed under the earliest revision it applies to
(docs/PACK_REVCONFIG.md, "Nothing inherits"): server/scripts/<rev>/ holds only
the files that had to change at that revision, and a world's list names every
other file where it already is. When a new revision changes a file, the newest
version of it is copied into server/scripts/<new>/ at the same path below the
revision folder, and the change is made there; the old file stays as it is,
named by the old world.

PATH names a file the old world compiles, from the content root
(`server/scripts/osrs243/quests/quest_cook/scripts/quest_cook.rs2`) or below its
revision folder (`quests/quest_cook/scripts/quest_cook.rs2`). For each one:

  - its newest version is the file the old world's list
    (pack/<old>/script.packsources) compiles for that path: the copy of a
    `<official> -> <copy>` line, a line naming the file, or the one file under
    a directory line;
  - it is copied, byte for byte, to server/scripts/<new>/<path>;
  - the new world's list, pack/<new>/script.packsources (started from the old
    world's when there is none), names the copy: a line naming the file is
    rewritten to the copy, and a file a directory line reaches gets
    `<every older version> -> <copy>` lines, with server/scripts/<new>/ as a
    directory line after the revisions' own. Every other line stays, so an
    unchanged file is still named where it is.

The kinds a world's builds can take a replacement of: `.rs2` (sscompile's
`--sources`) and `.spawn` (torirspack's map spawns read the same lines). A
`.constant` is swapped only where the list names it by itself. Any other file
a directory line reaches (a `.constant`, `.varp`, `.dbtable`, or a server
section, `.npc`, `.loc`, ...) is refused: the builds read those by folder and
would read both versions.

Then make the change in the copies. The new world's pack files
(pack/<new>/) are hand-kept: nothing regenerates them, and a script or spawn
file is named by the list alone. Exit 0 when every PATH was copied (or already
was), 2 on a refusal; nothing is written unless every PATH is accepted.
"""
import argparse
import os
import shutil
import sys

LIST = "script.packsources"
SCRIPTS = "server/scripts/"
# The kinds a `<official> -> <copy>` line takes out of a world's builds.
REPLACEABLE = (".rs2", ".spawn")
# A list may name these by themselves (sscompile --sources).
PER_FILE = (".rs2", ".constant")


class Refused(Exception):
    pass


def is_comment(line):
    s = line.strip()
    return not s or s.startswith(";") or s.startswith("#") or s.startswith("//")


def below_folder(path):
    """`server/scripts/<folder>/<rel>` -> (<folder>, <rel>). No folder below
    it means anything: a copy is the same file when it has the same <rel>."""
    if not path.startswith(SCRIPTS):
        raise Refused("%s: not under %s" % (path, SCRIPTS))
    folder, _, rel = path[len(SCRIPTS):].partition("/")
    if not rel:
        raise Refused("%s: no file below a folder of %s" % (path, SCRIPTS))
    return folder, rel


class SourcesList:
    """pack/<world>/script.packsources, its lines kept in order."""

    def __init__(self, lines):
        self.lines = list(lines)

    @classmethod
    def read(cls, path):
        with open(path, encoding="utf-8") as f:
            return cls(f.read().split("\n"))

    def text(self):
        return "\n".join(self.lines).rstrip("\n") + "\n"

    def dirs(self):
        return [l.strip()[:-1] for l in self.lines
                if not is_comment(l) and " -> " not in l and l.strip().endswith("/")]

    def files(self):
        return [l.strip() for l in self.lines
                if not is_comment(l) and " -> " not in l and not l.strip().endswith("/")]

    def replaced(self):
        out = []
        for l in self.lines:
            if not is_comment(l) and " -> " in l:
                a, _, b = l.strip().partition(" -> ")
                out.append((a.strip(), b.strip()))
        return out


def newest(content, sources, rel):
    """The path (from the content root) of the version of `rel` the world
    compiles, and how the list reaches it: "replaced", "file" or "dir"."""
    for official, copy in sources.replaced():
        if below_folder(official)[1] == rel:
            return copy, "replaced"
    for f in sources.files():
        if f.startswith(SCRIPTS) and below_folder(f)[1] == rel:
            return f, "file"
    found = [d + "/" + rel for d in sources.dirs()
             if os.path.isfile(os.path.join(content, d, rel))]
    if len(found) > 1:
        raise Refused("%s: %s directory lines reach it (%s): the list compiles it twice"
                      % (rel, len(found), " ".join(found)))
    if found:
        return found[0], "dir"
    raise Refused("%s: the old world's list names no such file" % rel)


def older_versions(content, sources, rel, new_dir):
    """Every version of `rel` under the list's directory lines but the new
    revision's own: each needs a `-> copy` line, or a build reads it too."""
    return [d + "/" + rel for d in sources.dirs()
            if d != new_dir and os.path.isfile(os.path.join(content, d, rel))]


def is_revision_dir(d):
    """`server/scripts/<rev>`: a Jagex revision's folder (osrs1, osrs243), not a
    world's (torirs)."""
    name = d[len(SCRIPTS):] if d.startswith(SCRIPTS) else ""
    return name.startswith("osrs") and name[4:].isdigit()


def plan(content, old_list, new_list, new, paths):
    """[(source, copy, rel)] and the new list's lines; Refused on any PATH the
    builds could not take."""
    new_dir = SCRIPTS + new
    out = SourcesList(new_list.lines)
    copies = []
    for path in paths:
        rel = below_folder(path)[1] if path.startswith("server/") else path.strip("/")
        source, how = newest(content, old_list, rel)
        copy = new_dir + "/" + rel
        ext = os.path.splitext(rel)[1]
        if how == "file":
            if ext not in PER_FILE:
                raise Refused("%s: a list line names it, and a list names only %s files"
                              % (source, " and ".join(PER_FILE)))
            out.lines = [copy if l.strip() == source else l for l in out.lines]
        else:
            if ext not in REPLACEABLE:
                raise Refused("%s: a directory line reaches it, and the builds take only a "
                              "%s file's replacement; change it in place, or name it on a "
                              "line of its own" % (source, " or ".join(REPLACEABLE)))
            if new_dir not in out.dirs():
                # A revision's folder goes after the revisions' own, before a
                # world's; a world's new folder after every other.
                at = None
                for i, l in enumerate(out.lines):
                    if is_revision_dir(new_dir) and not is_comment(l) and " -> " not in l and \
                            l.strip().endswith("/") and is_revision_dir(l.strip()[:-1]):
                        at = i
                if at is None:
                    at = max([i for i, l in enumerate(out.lines)
                              if not is_comment(l) and " -> " not in l
                              and l.strip().endswith("/")] or [len(out.lines) - 1])
                out.lines.insert(at + 1, new_dir + "/")
            olds = older_versions(content, out, rel, new_dir)
            if how == "replaced" and source != copy and source not in olds:
                olds.append(source)
            # A world's earlier copy, and every revision's version, go; the
            # new revision's copy is compiled in their place.
            out.lines = [l for l in out.lines if is_comment(l) or " -> " not in l or
                         below_folder(l.strip().partition(" -> ")[0])[1] != rel]
            last = max([i for i, l in enumerate(out.lines) if not is_comment(l)] or
                       [len(out.lines) - 1])
            for i, o in enumerate(olds):
                out.lines.insert(last + 1 + i, "%s -> %s" % (o, copy))
        copies.append((source, copy, rel))
    return copies, out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--content", default=os.path.join(here, "..", "OSRS-Content", "osrs-content"))
    ap.add_argument("--old", required=True, help="the revision the change starts from (osrs243)")
    ap.add_argument("--new", required=True, help="the new revision (osrs244)")
    ap.add_argument("paths", nargs="+", metavar="PATH")
    args = ap.parse_args(argv)
    content = os.path.abspath(args.content)
    old_path = os.path.join(content, "pack", args.old, LIST)
    new_path = os.path.join(content, "pack", args.new, LIST)
    try:
        if args.old == args.new:
            raise Refused("--old and --new are both %s" % args.old)
        if not os.path.isfile(old_path):
            raise Refused("%s: no list: the old world names no scripts" % old_path)
        old_list = SourcesList.read(old_path)
        if os.path.isfile(new_path):
            new_list = SourcesList.read(new_path)
        else:
            new_list = SourcesList(
                ["// The scripts the %s world compiles: %s's list, then each file %s changed,"
                 % (args.new, args.old, args.new),
                 "// copied into server/scripts/%s/ by tools/new_revision_scripts.py and named by"
                 % args.new,
                 "// a `<older version> -> <copy>` line (docs/PACK_REVCONFIG.md, \"Nothing inherits\")."]
                + [l for l in old_list.lines if not is_comment(l)])
        # A second run names the copies the first one made: the list the new
        # world already has is where the newest versions are.
        source_list = new_list if os.path.isfile(new_path) else old_list
        copies, out = plan(content, source_list, new_list, args.new, args.paths)
    except Refused as e:
        print("new_revision_scripts: %s" % e, file=sys.stderr)
        return 2
    for source, copy, rel in copies:
        dst = os.path.join(content, copy)
        if source == copy:
            print("  %s: already %s's own" % (rel, args.new))
            continue
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(os.path.join(content, source), dst)
        print("  %s -> %s" % (source, copy))
    os.makedirs(os.path.dirname(new_path), exist_ok=True)
    with open(new_path, "w", encoding="utf-8") as f:
        f.write(out.text())
    print("new_revision_scripts: %d file(s) in server/scripts/%s/, named by %s; make the change "
          "there (pack/%s/'s pack files are hand-kept; the list names the copies)"
          % (len(copies), args.new, os.path.relpath(new_path, content), args.new))
    return 0


if __name__ == "__main__":
    sys.exit(main())
