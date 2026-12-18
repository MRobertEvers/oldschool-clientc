#!/usr/bin/env python3
"""Where each number in a content .constant file came from.

    python3 tools/rsprox/constant_provenance.py <file.constant> [--flags-only] [--name REGEX] [--skip REGEX]

For every `^name = value` line, the comment block above it (the run of `//`
lines before it, shared by every constant up to the next comment) is searched
for the recordings it cites, and each cited session is looked up on the RSProx
index (tools/rsprox/rsprox_index.py) for its activity. A constant is then:

    normal     cites at least one normal-world session
    SEASONAL   cites only Leagues / Grid Master / Deadman sessions: a duration or a
               count may stand, an absolute damage value may not (the recorder
               takes about x0.86 on Grid Master; rsprox skill, "Reading traps")
    NO-REC     cites no recording at all (the wiki, Near-Reality, a guide, a guess)
    no-count   (beside the above) its comment states no count ("12/12", "8 of 8")

Citations understood: "index N", "rsprox.net N", "net:N", "sub-N" (Scim.GG's),
and the older "RSProx N[/N...]" form, whose numbers are rsprox.net ids. Tick
marks ("[4534]", "t7248") are not sessions. What it resolved is printed with
each row, so a misread citation shows.

Why (2026-12-18, docs/rsprox-analysis/cox/olm.md): the Great Olm's teleport,
crystal and bomb damage were fitted on Grid Master sessions and labelled
RECORDED, while the one normal-world kill (index 4392) disagreed with them for
two months. A row of this tool would have read SEASONAL for each.
"""
import argparse
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rsprox_index  # noqa: E402

SEASONAL = re.compile(r"leagues|grid master|deadman|tournament|speedrun", re.I)
CONST = re.compile(r"^\^([A-Za-z0-9_]+)\s*=\s*(.+?)\s*$")
COUNT = re.compile(r"\b\d+\s*(?:/|of)\s*\d+\b")
CITES = [
    ("index", re.compile(r"\bindex(?:es)?\s+((?:\d{2,5}(?:\s*(?:,|/|and)\s*)?)+)", re.I)),
    ("net", re.compile(r"\brsprox\.net\s+((?:\d{2,5}(?:\s*(?:,|/|and)\s*)?)+)", re.I)),
    ("net", re.compile(r"\bnet:(\d{2,5})")),
    ("net", re.compile(r"\bsub-(\d{2,5})")),
]
# "RSProx 3282 t7248", "RSProx solo 3282/3285/843/3389": the numbers in the
# clause after the word, up to ; ) or a sentence end
LEGACY = re.compile(r"\bRSProx\b(?!\.net)([^;)]*)")
LEGACY_NUM = re.compile(r"(?<![\[t\d])\b(\d{3,5})\b(?!\])")


def blocks(path):
    """(name, value, comment text, line) for every constant."""
    out, comment, fresh = [], [], False
    with open(path, encoding="utf-8") as handle:
        for number, line in enumerate(handle, 1):
            text = line.strip()
            if text.startswith("//"):
                if not fresh:
                    comment, fresh = [], True
                comment.append(text[2:].strip())
                continue
            match = CONST.match(text)
            if match:
                fresh = False
                out.append((match.group(1), match.group(2), " ".join(comment), number))
            elif not text:
                fresh = False
    return out


def cited(comment):
    """[(kind, id)] in the order cited, each once."""
    seen, out = set(), []

    def add(kind, number):
        key = (kind, int(number))
        if key not in seen:
            seen.add(key)
            out.append(key)

    for kind, pattern in CITES:
        for match in pattern.finditer(comment):
            for number in re.findall(r"\d{2,5}", match.group(1)):
                add(kind, number)
    for match in LEGACY.finditer(comment):
        for number in LEGACY_NUM.findall(match.group(1)):
            add("net", number)
    return out


SESSIONS = {}


def session(kind, number):
    key = (kind, number)
    if key not in SESSIONS:
        try:
            index_id = number if kind == "index" else rsprox_index.resolve("net:%d" % number)
            SESSIONS[key] = rsprox_index.call("/api/sessions/%d" % index_id)
        except (AssertionError, OSError, ValueError) as error:
            SESSIONS[key] = {"id": None, "activity": None, "error": str(error)}
    return SESSIONS[key]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("constant_file")
    parser.add_argument("--flags-only", action="store_true", help="print only SEASONAL and NO-REC rows")
    parser.add_argument("--name", help="only constants whose name matches this regex")
    parser.add_argument("--skip", default=r"_v_",
                        help="leave out constants whose name matches (default: register slots, _v_)")
    args = parser.parse_args()
    assert os.path.isfile(args.constant_file), "no such file: " + args.constant_file

    totals = {"normal": 0, "SEASONAL": 0, "NO-REC": 0}
    for name, value, comment, line in blocks(args.constant_file):
        if args.name and not re.search(args.name, name):
            continue
        if args.skip and re.search(args.skip, name):
            continue
        refs = cited(comment)
        normal, seasonal, notes = [], [], []
        for kind, number in refs:
            found = session(kind, number)
            label = ("index %d" % number) if kind == "index" else ("net %d" % number)
            if found.get("id") is None:
                notes.append(label + "?")
            elif SEASONAL.search(found.get("activity") or ""):
                seasonal.append("%s (%s)" % (label, found["activity"]))
            else:
                normal.append(label)
        verdict = "normal" if normal else ("SEASONAL" if seasonal else "NO-REC")
        totals[verdict] += 1
        if args.flags_only and verdict == "normal":
            continue
        count = "" if COUNT.search(comment) else "  no-count"
        print("%-8s %5d  %-36s = %-8s%s" % (verdict, line, name, value[:8], count))
        for label in normal + seasonal + notes:
            print("               %s" % label)
    print("\n%d normal, %d SEASONAL, %d NO-REC" % (totals["normal"], totals["SEASONAL"], totals["NO-REC"]))


if __name__ == "__main__":
    main()
