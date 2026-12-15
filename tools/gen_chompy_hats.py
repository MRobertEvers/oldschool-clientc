#!/usr/bin/env python3
"""Derive the chompy hat ladder from the pinned wiki.

Plan: docs/NEAR_REALITY_CONTENT_QUEUE.md slice C16.

Eighteen hats at eighteen kill counts. The cache ships them as `cbhat1`..
`cbhat18` -- opaque names with no rank word and no "chompy" in them, which is
why a name search finds nothing and the count has to come from somewhere else.
It comes from here, and the fact that the wiki's table is also exactly eighteen
rows is the cross-check.

The ladder starts at **30** kills, not at the first rank. Rantz's rank ladder
has twenty-two rungs and the bottom four -- Ogre Novice, Beginner, Ogre Learner,
Learner -- have no hat at all. One-hat-per-rank invents four that do not exist.
"""
import argparse
import io
import os
import re
import sys

import home_blocks

SRC = "docs/minigames/chompy/sources/Chompy_bird_hunting.wiki"
DEFAULT_CONTENT = "OSRS-Content/osrs-content"
DEST_REL = ("server/scripts/osrs243/quests/quest_chompybird/"
            "configs/chompy_hats.enum")
# Replaced by main() from --content; the default spells the same path as before.
DEST = os.path.join(DEFAULT_CONTENT, DEST_REL)

HEADER = """// Chompy hat ladder -- GENERATED, do not hand-edit.
//
// Written by tools/gen_chompy_hats.py from the pinned wiki. Hand edits belong
// in the manifest's [extra:] section.
//
// [cache] The hats are `cbhat1`..`cbhat18`. Eighteen objs, eighteen wiki
// thresholds, same order -- and the cache names carry no rank word, so the
// pairing cannot be checked by reading either side alone.
"""


def parse(path):
    with io.open(path, encoding="utf-8", errors="replace") as fh:
        text = fh.read()
    start = text.find("==Chompy hats==")
    if start < 0:
        return []
    body = text[start:]
    end = body.find("\n|}")
    if end > 0:
        body = body[:end]
    rows = []
    pending = None
    for line in body.split("\n"):
        line = line.strip()
        m = re.fullmatch(r"\|([\d,]+)", line)
        if m:
            pending = int(m.group(1).replace(",", ""))
            continue
        if pending is not None and line.startswith("|{{plinkt|"):
            label = re.search(r"txt=([^}]+)", line)
            rows.append((pending, label.group(1) if label else ""))
            pending = None
    return rows


def render(rows):
    out = [HEADER, "[chompy_hat_kills]", "inputtype=int", "outputtype=int",
           "default=-1"]
    for i, (kills, _label) in enumerate(rows):
        out.append("val=%d,%d" % (i, kills))
    out.append("")
    out.append("[chompy_hat_obj]")
    out.append("inputtype=int")
    out.append("outputtype=obj")
    out.append("default=null")
    for i, _row in enumerate(rows):
        out.append("val=%d,cbhat%d" % (i, i + 1))
    out.append("")
    out.append("[chompy_hat_name]")
    out.append("inputtype=int")
    out.append("outputtype=string")
    out.append("default=none")
    for i, (_kills, label) in enumerate(rows):
        out.append("val=%d,%s" % (i, label))
    out.append("")
    return "\n".join(out)



def from_cwd(path):
    """`path` relative to the working directory when it is under it, so a
    --content naming the default tree absolutely prints what it always did."""
    rel = os.path.relpath(path)
    return path if rel == ".." or rel.startswith(".." + os.sep) else rel

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--content", default=DEFAULT_CONTENT,
                    help="the content tree (default: %(default)s, from the repository root)")
    args = ap.parse_args()
    global DEST
    DEST = from_cwd(os.path.join(args.content, DEST_REL))

    rows = parse(SRC)
    print("gen_chompy_hats: %d hat(s), %s..%s kills"
          % (len(rows), rows[0][0] if rows else "-",
             rows[-1][0] if rows else "-"))
    if len(rows) != 18:
        print("gen_chompy_hats: expected 18 rows to match cbhat1..cbhat18, "
              "got %d" % len(rows), file=sys.stderr)
        return 1
    if [k for k, _ in rows] != sorted(k for k, _ in rows):
        print("gen_chompy_hats: thresholds are not ascending", file=sys.stderr)
        return 1

    text = render(rows)
    # The records live in their homes (docs/ORGANIZE.md): this generator owns
    # the keys its rendered blocks state and updates exactly those, in place
    # (tools/home_blocks.py), wherever pack/osrs243/enum.packsources says the
    # record is.
    problems = home_blocks.sync(args.content, "osrs243", "enum", text, args.check, "gen_chompy_hats")
    if problems:
        print("gen_chompy_hats: %d record(s) %s" % (problems, "stale -- re-run without --check"
                                         if args.check else "not written"), file=sys.stderr)
        return 1
    print("gen_chompy_hats: %s" % ("up to date" if args.check else "its records are current in their homes"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
