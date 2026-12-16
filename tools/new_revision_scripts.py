#!/usr/bin/env python3
"""A new revision's own copies of the files it changes.

usage: new_revision_scripts.py [--content DIR] --old WORLD --new WORLD [--feature F] SPEC...

Authored content is filed under the earliest revision it applies to
(docs/PACK_REVCONFIG.md, "Nothing inherits"), and a world's lists
(pack/<world>/<kind>.packsources) name every file it builds, wherever it is.
When a new revision changes a file, the newest version of it is copied into
the new revision's own folder of the same feature (tools/content_layout.py:
scripts/<feature>/<new>/<name>), the new world's list names the copy in the
original's place, and the change is made in the copy; the old file stays as it
is, named by the old world.

SPEC names one file the old world builds: its path from the content root, or
its file name after any of its folders (tools/world_lists.py find: e.g.
`quests/quest_cook/quest_cook.rs2`). For each one:

  - its newest version is the file the new world's lists name for it when
    the new world has lists (a second run), else the old world's;
  - it is copied, byte for byte, to content_layout.home(<feature>, <new>,
    <name>), the feature and name from content_layout.split of the file (or
    --feature F and its file name, for a file the layout names no feature of);
  - the new world's list of that kind (each list started from the old
    world's when the new world has none) names the copy on the original's
    line. The list stays sorted; spawn.packsources keeps its load order.

Then make the change in the copies. The new world's pack files
(pack/<new>/) are hand-kept: nothing regenerates them, and a file is named by
its list alone. Exit 0 when every SPEC was copied (or already was), 2 on a
refusal; nothing is written unless every SPEC is accepted.
"""
import argparse
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402
import revconfig_lists  # noqa: E402

COMMENT = ("//", ";", "#")


class Refused(Exception):
    pass


def is_comment(line):
    s = line.strip()
    return not s or s.startswith(COMMENT)


class World:
    """A world's lists: {list name: [lines]}, the lines kept as written."""

    def __init__(self, content, world):
        self.content, self.world = content, world
        self.lists = {}
        d = os.path.join(content, "pack", world)
        if os.path.isdir(d):
            for f in sorted(os.listdir(d)):
                if f.endswith(".packsources"):
                    with open(os.path.join(d, f), encoding="utf-8") as fh:
                        self.lists[f] = fh.read().split("\n")

    def names(self):
        """[(list name, path)] of every file a list names."""
        return [(n, l.strip()) for n, lines in self.lists.items() for l in lines if not is_comment(l)]

    def find(self, spec):
        """(list name, path) of the one file of the lists `spec` names."""
        spec = spec.strip("/")
        exact = [(n, p) for n, p in self.names() if p == spec]
        found = exact or [(n, p) for n, p in self.names() if matches(p, spec)]
        found = sorted(set(found))
        if not found:
            raise Refused("%s: the %s world's lists name no such file" % (spec, self.world))
        if len(found) > 1:
            raise Refused("%s: names %d files of the %s world's lists (%s): name more of its folders"
                          % (spec, len(found), self.world, " ".join(p for _, p in found)))
        return found[0]

    def text(self, name):
        lines = list(self.lists[name])
        while lines and lines[-1] == "":
            lines.pop()
        head = []
        while lines and is_comment(lines[0]):
            head.append(lines.pop(0))
        if name not in revconfig_lists.ORDERED:
            lines = sorted(l for l in lines if not is_comment(l))
        return "\n".join(head + lines) + "\n"


def matches(path, spec):
    want, have = spec.split("/"), path.split("/")
    return have[-1] == want[-1] and all(d in set(have[:-1]) for d in want[:-1])


def copy_path(source, new, feature, worlds):
    home = content_layout.split(source, worlds)
    if home:
        return content_layout.home(home[0], new, home[2])
    if not feature:
        raise Refused("%s: the layout names no feature of it: say which with --feature" % source)
    return content_layout.home(feature, new, os.path.basename(source))


def plan(content, old, new, specs, feature=None):
    """[(source, copy)] and the new world's lists; Refused on any SPEC."""
    worlds = set(content_layout.worlds(content)) | {new}
    old_w = World(content, old)
    if not old_w.lists:
        raise Refused("pack/%s/: no lists: the old world names no files" % old)
    new_w = World(content, new)
    second = bool(new_w.lists)
    if not second:
        header = ["// The files the %s world builds: %s's list, then each file %s changed,"
                  % (new, old, new),
                  "// copied into its feature's %s folder by tools/new_revision_scripts.py"
                  % new,
                  "// (docs/PACK_REVCONFIG.md, \"Nothing inherits\")."]
        new_w.lists = {n: header + [l for l in lines if not is_comment(l)]
                       for n, lines in old_w.lists.items()}
    copies = []
    for spec in specs:
        name, source = (new_w if second else old_w).find(spec)
        copy = copy_path(source, new, feature, worlds)
        if source != copy:
            new_w.lists[name] = [copy if l.strip() == source else l for l in new_w.lists[name]]
        copies.append((source, copy))
    return copies, new_w


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--content", default=os.path.join(here, "..", "OSRS-Content", "osrs-content"))
    ap.add_argument("--old", required=True, help="the world the change starts from (osrs243)")
    ap.add_argument("--new", required=True, help="the new revision's world (osrs244)")
    ap.add_argument("--feature", help="the feature of a file the layout names none of")
    ap.add_argument("specs", nargs="+", metavar="SPEC")
    args = ap.parse_args(argv)
    content = os.path.abspath(args.content)
    try:
        if args.old == args.new:
            raise Refused("--old and --new are both %s" % args.old)
        copies, new_w = plan(content, args.old, args.new, args.specs, args.feature)
    except Refused as e:
        print("new_revision_scripts: %s" % e, file=sys.stderr)
        return 2
    for source, copy in copies:
        if source == copy:
            print("  %s: already %s's own" % (copy, args.new))
            continue
        dst = os.path.join(content, copy)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(os.path.join(content, source), dst)
        print("  %s -> %s" % (source, copy))
    d = os.path.join(content, "pack", args.new)
    os.makedirs(d, exist_ok=True)
    for name in sorted(new_w.lists):
        with open(os.path.join(d, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(new_w.text(name))
    print("new_revision_scripts: %d file(s) the %s world's own, named by pack/%s/; make the change "
          "there (pack/%s/'s pack files are hand-kept; the lists name the copies)"
          % (len(copies), args.new, args.new, args.new))
    return 0


if __name__ == "__main__":
    sys.exit(main())
