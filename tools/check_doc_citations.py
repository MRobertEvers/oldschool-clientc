#!/usr/bin/env python3
"""Every citation of a docs/ heading names a heading that exists.

Code and documents cite a section of a document by its heading:

    (docs/PACK_REVCONFIG.md, "How unpinned names get ids")
    docs/MAPED_SESSIONS.md "Where things go"
    see docs/PACK_REVCONFIG.md, section "Membership"

This reads every tracked text file, finds each `docs/<FILE>.md` (or a bare
`<FILE>.md` that is a file of docs/) followed by a quoted heading -- through
a comma, the word `section`, and the comment markers of a wrapped line -- and
checks that docs/<FILE>.md has a heading of that text (`#` lines; backticks,
case and spacing ignored), or one that starts with it at a word boundary, a
section number before it ignored: a citation may shorten its heading ("The
extras world" names "The extras world: `torirs_extras`", "Constant strings"
names "2.5 Constant strings by pointer").
A quote that starts in lower case or holds "..." is prose quoted from the
document, not a heading, and is not checked. A renamed heading leaves its
citations pointing at nothing; this names each one, `file:line: docs/X.md
"heading"`.

    python3 tools/check_doc_citations.py [--repo .] [--all]

Without --all, the files dated records keep (SKIP below) are not read: an old
citation in a record is history. Exit 1 on any citation of a missing heading.
"""

import argparse
import fnmatch
import os
import re
import subprocess
import sys

# Dated records and recorded data: their citations are what the documents said
# then.
SKIP = (
    "tools/perf/results/**",
    "test/quests/orchestrator/**",
    "tools/organize_data/**",
    "docs/handoff/**",
    "docs/archive/**",
)

TEXT_EXT = {".c", ".h", ".py", ".sh", ".mk", ".md", ".ini", ".js", ".mjs", ".ts", ".tsx", ".lua", ".ps1",
            ".txt", ".json", ".rs2", ".cs2", ".toml", ".yml", ".yaml", ".cmd", ".bat", ".inc", ".cpp", ".m"}
TEXT_NAMES = {"makefile", "Makefile"}

# A comment marker that starts a wrapped line: dropped when lines are joined.
LEAD = re.compile(r"^\s*(?:\*+/?|//+|#+|;+|--+|>+|/\*+)?\s?")
CITE = re.compile(r"(?:docs/)?(?P<file>[A-Za-z][A-Za-z0-9_]*\.md)[,:]?\s+(?:section\s+|heading\s+)?"
                  r"[\"“](?P<head>[^\"”\n]{3,160}?)[\"”]")


def is_heading_cite(head):
    """A quote shaped like a heading: not prose quoted from the document."""
    return "..." not in head and "\u2026" not in head and not head[:1].islower()


def heading_exists(head, found):
    want = norm(head)
    for h in found:
        h = re.sub(r"^[0-9][0-9.]*\s+", "", h)
        if h == want or (h.startswith(want) and not h[len(want)].isalnum()):
            return True
    return False


def norm(text):
    return re.sub(r"\s+", " ", text.replace("`", "").replace("*", "")).strip().lower()


def headings(path, cache={}):
    if path not in cache:
        found = set()
        fence = False
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.lstrip().startswith("```"):
                    fence = not fence
                    continue
                m = None if fence else re.match(r"^#{1,6}\s+(.*?)\s*#*\s*$", line)
                if m:
                    found.add(norm(m.group(1)))
        cache[path] = found
    return cache[path]


def tracked(repo):
    out = subprocess.run(["git", "-C", repo, "ls-files", "-z"], capture_output=True, check=True).stdout
    return [p for p in out.decode("utf-8", "replace").split("\0") if p]


def is_text(rel):
    base = os.path.basename(rel)
    return base in TEXT_NAMES or os.path.splitext(base)[1].lower() in TEXT_EXT


def citations(text):
    """(line number, file, heading) of each citation in `text`."""
    lines = text.split("\n")
    joined = []
    starts = []
    at = 0
    for line in lines:
        piece = LEAD.sub("", line, count=1) if joined else line
        starts.append(at)
        joined.append(piece)
        at += len(piece) + 1
    flat = "\n".join(joined).replace("\n", " ")
    for m in CITE.finditer(flat):
        lo, hi = 0, len(starts) - 1
        while lo < hi:
            mid = (lo + hi + 1) // 2
            if starts[mid] <= m.start():
                lo = mid
            else:
                hi = mid - 1
        yield lo + 1, m.group("file"), m.group("head")


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--repo", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--all", action="store_true", help="read the dated records too")
    args = ap.parse_args(argv)
    docs = os.path.join(args.repo, "docs")
    bad = 0
    count = 0
    for rel in tracked(args.repo):
        if not is_text(rel) or (not args.all and any(fnmatch.fnmatch(rel, g) for g in SKIP)):
            continue
        path = os.path.join(args.repo, rel)
        try:
            with open(path, encoding="utf-8", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        if ".md" not in text:
            continue
        for line, name, head in citations(text):
            doc = os.path.join(docs, name)
            if not os.path.isfile(doc):
                continue
            if not is_heading_cite(head):
                continue
            count += 1
            if not heading_exists(head, headings(doc)):
                print('%s:%d: docs/%s "%s": no such heading' % (rel, line, name, head))
                bad += 1
    print("check_doc_citations: %d citation(s) of a docs/ heading, %d of a missing one" % (count, bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
