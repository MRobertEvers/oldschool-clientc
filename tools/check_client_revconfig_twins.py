#!/usr/bin/env python3
"""A world's client revconfig that runs another revision's client is that
revision's, except where it says which pack revconfig it is.

revconfig/torirs/client_revconfig_torirs.ini is client_revconfig_osrs243.ini
with its own header and its own `[pack] revconfig` (a stamped world refuses a
login naming another stem); its _ui file is osrs243's. Every other byte is the
same, so an edit to osrs243's cannot leave the live world's client behind.
Exits 1 naming the first line that differs."""

import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (world, the revision whose client it runs)
TWINS = [("torirs", "osrs243"), ("torirs_extras", "osrs243")]


def body(path, stem):
    """The file from its first non-comment line, the [pack] stem made neutral."""
    lines = open(path, encoding="utf-8").read().split("\n")
    start = next(i for i, l in enumerate(lines) if l.strip() and not l.startswith(";"))
    return [l.replace("revconfig = pack_revconfig_%s.ini" % stem, "revconfig = <stem>")
            for l in lines[start:]]


def main():
    bad = 0
    for world, rev in TWINS:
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
    print("client revconfig twins: %s" % ", ".join("%s = %s but [pack]" % t for t in TWINS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
