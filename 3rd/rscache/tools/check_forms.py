#!/usr/bin/env python3
"""Canonical forms take bytes, not a revision; revision tables are data.

    python3 tools/check_forms.py [rscache-root]   (or: make -C 3rd/rscache check-forms)

Scans src/forms/**/*.{c,h,inc} and fails on any of:

  profile    `struct RSCache` (the profile; `struct RSCache_Buffer` etc. are
             fine), `cache->`, or `->rev` -- a form never sees the profile.
  revision   `->revision`
  lineage    RSCache_IsDat1 / RSCache_IsOsrs / RSCache_IsRs2Dat2
  quirk      RSCache_HasQuirk
  ladder     RSCache_RevisionAtLeast*
  flags      `flags & RSCACHE_`

`*_slots.h` and the public-entry shims `*_api.c` are exempt from `profile`
only: they are the one place a profile is consulted. They are not exempt from
the others.

Scans src/revisions/tables/*.c and src/revisions/slots/*.h and fails on
`if`, `switch`, `for`, `while` or `?` (logic): those files are data.

Scans every src/**/*.{c,h,inc} outside src/porcelain/ and fails on an
`#include` of a `porcelain/` header (rule `porcelain`): porcelain
(src/porcelain/README.md) sits above the plumbing -- datatypes, forms,
revisions, the containers and buffer -- and the plumbing never reaches up.
include/rscache.h and rscache_unity.c are outside src/ and may include it.

Scans every src/**/*.{c,h,inc} and fails on a name of the deleted revision
ladder (rule `deleted`): RSCache_RevisionAtLeast*, the per-type codec pins
(`codec[...]`, RSCACHE_CODEC_*, RSCache_CodecVersionOr, *CodecVersion,
*EncodeCodec), group revisions (`group_revision`, RSCache_GroupRevision,
RSCache_Profile[Set]GroupRevision, RSCACHE_GROUP_REVISION_UNKNOWN), the
RSCACHE_TYPE_* entries that only indexed those arrays, the per-revision
profile constructors RSCache_ProfileDat{1,2}* (the two kept wrappers,
RSCache_ProfileDat2Osrs242 and RSCache_ProfileDat1Lc254, excepted), and the
flag words that carried a layout between two rscache functions
(`flags_for`, RSCache_Dat2ConfigHitsplatFlags, RSCACHE_CONFIG_HITSPLAT_*).
A layout is named by the revision table (src/revisions/tables/*.c), never
by an era ladder or a pinned number.

Scans src/datatypes/**/*.{c,h,inc} and fails on RSCache_IsDat1 /
RSCache_IsOsrs / RSCache_IsRs2Dat2 / RSCache_HasQuirk (rule `identity`):
a decoder or encoder learns its layout from the form its table names. The
identity helpers remain for callers that need the game itself (record
addressing, the client's own era switches).

Comments and string literals are ignored. Prints each hit and `total N`;
exits 1 when N > 0.
"""
import os
import re
import sys

# An rscache root may be passed to lint a copy (e.g. a scratch tree seeded
# with violations); the default is the tree this script lives in.
RSCACHE = (os.path.abspath(sys.argv[1]) if len(sys.argv) > 1
           else os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FORMS = os.path.join(RSCACHE, "src", "forms")
DATA_DIRS = [
    os.path.join(RSCACHE, "src", "revisions", "tables"),
    os.path.join(RSCACHE, "src", "revisions", "slots"),
]

FORM_RULES = [
    ("profile", re.compile(r"\bstruct\s+RSCache\b|\bcache\s*->|->\s*rev\b")),
    ("revision", re.compile(r"->\s*revision\b")),
    ("lineage", re.compile(r"\bRSCache_Is(?:Dat1|Osrs|Rs2Dat2)\b")),
    ("quirk", re.compile(r"\bRSCache_HasQuirk\b")),
    ("ladder", re.compile(r"\bRSCache_RevisionAtLeast\w*")),
    ("flags", re.compile(r"\bflags\s*&\s*RSCACHE_")),
]
PROFILE_EXEMPT = re.compile(r"(_slots\.h|_api\.c)$")

SRC = os.path.join(RSCACHE, "src")
DATATYPES = os.path.join(SRC, "datatypes")

DELETED_RULES = [
    ("deleted", re.compile(
        r"\bRSCache_RevisionAtLeast\w*"
        r"|\bcodec\s*\["
        r"|\bRSCACHE_CODEC_\w+"
        r"|\bRSCache_CodecVersionOr\b"
        r"|\bRSCache_\w*CodecVersion\b"
        r"|\bRSCache_\w*EncodeCodec\b"
        r"|\bgroup_revision\b"
        r"|\bRSCache_(?:Profile(?:Set)?)?GroupRevision\b"
        r"|\bRSCACHE_GROUP_REVISION_UNKNOWN\b"
        r"|\bRSCACHE_TYPE_(?:ANIMAYA|BAS|CLIENTSCRIPT|FONT|FRAME|FRAMEMAP"
        r"|MAPSQUARES|MAP_LOCS|MAP_TERRAIN|MODEL|SOUND|SPRITE|TEXTURE"
        r"|WORLDMAP|COUNT)\b"
        r"|\bRSCache_ProfileDat[12](?!Osrs242\b|Lc254\b)\w+"
        r"|\bflags_for\b"
        r"|\bRSCache_Dat2ConfigHitsplatFlags\b"
        r"|\bRSCACHE_CONFIG_HITSPLAT_\w+")),
]
IDENTITY_RULES = [
    ("identity", re.compile(r"\bRSCache_(?:Is(?:Dat1|Osrs|Rs2Dat2)|HasQuirk)\b")),
]
PORCELAIN = os.path.join(SRC, "porcelain")
PORCELAIN_INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^">]*)[">]')

DATA_RULES = [
    ("logic", re.compile(r"\b(?:if|switch|for|while)\b|\?")),
]


def strip_comments_and_strings(text):
    """Blank out comments and string/char literals, keeping line structure."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(c + " " * max(0, j - i - 2) + (c if j - i >= 2 else ""))
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def scan(path, rules, exempt_profile=False):
    hits = []
    with open(path, encoding="latin-1") as f:
        raw = f.read()
    code = strip_comments_and_strings(raw).split("\n")
    lines = raw.split("\n")
    for number, line in enumerate(code, 1):
        for name, rule in rules:
            if exempt_profile and name == "profile":
                continue
            if rule.search(line):
                rel = os.path.relpath(path, RSCACHE)
                hits.append("%s:%d: %s: %s" % (rel, number, name, lines[number - 1].strip()))
    return hits


def scan_porcelain_includes(path):
    """Includes are matched on the raw line: the path is a string literal."""
    hits = []
    with open(path, encoding="latin-1") as f:
        for number, line in enumerate(f, 1):
            match = PORCELAIN_INCLUDE.match(line)
            if match and re.search(r"(^|/)porcelain/", match.group(1)):
                rel = os.path.relpath(path, RSCACHE)
                hits.append("%s:%d: porcelain: %s" % (rel, number, line.strip()))
    return hits


def walk(root, suffixes):
    if not os.path.isdir(root):
        return
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames.sort()
        for filename in sorted(filenames):
            if filename.endswith(suffixes):
                yield os.path.join(dirpath, filename)


def main():
    hits = []
    for path in walk(FORMS, (".c", ".h", ".inc")):
        hits += scan(path, FORM_RULES, bool(PROFILE_EXEMPT.search(path)))
    for root in DATA_DIRS:
        for path in walk(root, (".c", ".h")):
            hits += scan(path, DATA_RULES)
    for path in walk(SRC, (".c", ".h", ".inc")):
        hits += scan(path, DELETED_RULES)
        if path.startswith(DATATYPES + os.sep):
            hits += scan(path, IDENTITY_RULES)
        if not path.startswith(PORCELAIN + os.sep):
            hits += scan_porcelain_includes(path)
    for hit in hits:
        print(hit)
    print("total %d" % len(hits))
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
