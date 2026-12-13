#!/usr/bin/env python3
"""A world's client revconfig that runs another revision's client is that
revision's, except where it says which pack revconfig it is.

revconfig/torirs/client_revconfig_torirs.ini is client_revconfig_osrs243.ini
with its own header and its own `[pack] revconfig` (a stamped world refuses a
login naming another stem); its _ui file is osrs243's. Every other byte is the
same, so an edit to osrs243's cannot leave the live world's client behind.
Exits 1 naming the first line that differs."""

import configparser
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONTENT = os.path.join(REPO, "OSRS-Content", "osrs-content")
LABELLED = re.compile(r"^osrs[0-9]+$")


def twins():
    """[(world, the revision whose client it runs)], found rather than listed:
    every revconfig/<world>/ that is not a labelled revision's and whose
    client revconfig names its own pack (`[pack] revconfig =
    pack_revconfig_<world>.ini`), so a world tools/revconfig_new.py makes is
    checked with no edit here. The revision is the world's pack revconfig's
    `[sources] rev` when the content tree is checked out, else the labelled
    revision whose client revconfig the world's matches (none: the world is
    reported against the tree's default, osrs243, and fails)."""
    out = []
    top = os.path.join(REPO, "revconfig")
    for world in sorted(os.listdir(top)):
        path = os.path.join(top, world, "client_revconfig_%s.ini" % world)
        if LABELLED.match(world) or not os.path.isfile(path):
            continue
        if "revconfig = pack_revconfig_%s.ini" % world not in open(path, encoding="utf-8").read():
            continue
        ini = configparser.ConfigParser(inline_comment_prefixes=(";",), strict=False,
                                        interpolation=None)
        ini.read(os.path.join(CONTENT, "pack", world, "pack_revconfig_%s.ini" % world),
                 encoding="latin-1")
        rev = ini.get("sources", "rev", fallback=None)
        if rev is None:
            revs = [r for r in sorted(os.listdir(top)) if LABELLED.match(r) and os.path.isfile(
                os.path.join(top, r, "client_revconfig_%s.ini" % r))]
            rev = next((r for r in revs if body(path, world) == body(
                os.path.join(top, r, "client_revconfig_%s.ini" % r), r)), "osrs243")
        out.append((world, rev))
    return out


def body(path, stem):
    """The file from its first non-comment line, the [pack] stem made neutral."""
    lines = open(path, encoding="utf-8").read().split("\n")
    start = next(i for i, l in enumerate(lines) if l.strip() and not l.startswith(";"))
    return [l.replace("revconfig = pack_revconfig_%s.ini" % stem, "revconfig = <stem>")
            for l in lines[start:]]


def main():
    bad = 0
    found = twins()
    for world, rev in found:
        for suffix in ("", "_ui"):
            a = os.path.join(REPO, "revconfig", world, "client_revconfig_%s%s.ini" % (world, suffix))
            b = os.path.join(REPO, "revconfig", rev, "client_revconfig_%s%s.ini" % (rev, suffix))
            if suffix:
                same = open(a, "rb").read() == open(b, "rb").read()
                if not same:
                    print("%s differs from %s: copy it" % (os.path.relpath(a, REPO),
                                                           os.path.relpath(b, REPO)))
                    bad += 1
                continue
            la, lb = body(a, world), body(b, rev)
            if la != lb:
                n = next((i for i, (x, y) in enumerate(zip(la, lb)) if x != y), min(len(la), len(lb)))
                print("%s differs from %s past its header and [pack] (body line %d): %r vs %r"
                      % (os.path.relpath(a, REPO), os.path.relpath(b, REPO), n + 1,
                         la[n] if n < len(la) else None, lb[n] if n < len(lb) else None))
                bad += 1
            elif "revconfig = pack_revconfig_%s.ini" % world not in open(a).read():
                print("%s does not name pack_revconfig_%s.ini" % (os.path.relpath(a, REPO), world))
                bad += 1
    if bad:
        return 1
    print("client revconfig twins: %s" % ", ".join("%s = %s but [pack]" % t for t in found))
    return 0


if __name__ == "__main__":
    sys.exit(main())
