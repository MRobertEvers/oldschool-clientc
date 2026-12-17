#!/usr/bin/env python3
"""No program, test or tool in this repository names the content tree's old places.

The content tree's layout is "area, then world" (tools/content_layout.py): a
feature's files of one world are under scripts/<feature>/<world>/, clientscripts
under clientscripts/<world>/, and configs/<world>/ keeps only the world's tables
(the .bin/.memberpack/.order/.pack files and its .revision). A tool finds a
file by the world's lists (tools/world_lists.py) and chooses a new file's path
with content_layout.py; it never spells a path. This fails on every line of a
file tracked (or new and not ignored) under src/, 3rd/, tools/ or test/ that
names
    the old server folder (OLD_SERVER below, spelled out or as two path parts)
    the old server pack folder (OLD_SERVER_PACK, the same two ways)
    configs/<world>/<a file that is not a table>, or a folder below it
    an id ledger, <ns>.alloc (OLD_LEDGER): ids and names are pack/<world>/<ns>.pack
    the old lanes' folder, ported/ (OLD_LANES)
    pack/<world>/<ns>.client or .server, by a world, a variable or a glob: there
        are no membership files (a world's pinned names are its client's)
    a pack/ or configs/ folder below a tree's folder that a variable names, as
        the lanes had (`%s/%s/pack`, `{tree}/{dest}/configs`, `lane + "/pack/"`):
        a world's tables are <content>/pack/<world>/
    configs/<the tree's revision>, found by its name (configs/ is read only
        through what a world's pack files and revconfig state)
    the npc ledgers' folders (OLD_NPC_LEDGERS: per-npc stats, combat and
        movement files, deleted 2026-12-17), as a path or a quoted folder name:
        an npc's values are its record's block
where <world> is any folder of the content tree's pack/ and every osrs<N>.

    python3 tools/check_old_paths.py [--repo .] [--content OSRS-Content/osrs-content] [--pending]

ALLOW names the files that may: history and recorded data, each with the reason.
PENDING names the files other packages still own (they change them before the
move is applied); --pending lists their lines too. Exit 1 on any other line,
or on an ALLOW entry that matches no file.
"""

import argparse
import fnmatch
import os
import re
import subprocess
import sys

# Spelled in two halves so this file does not name them.
OLD_SERVER = "server" + "/scripts"
OLD_SERVER_PACK = "server" + "/pack"
OLD_LEDGER = "." + "alloc"
OLD_LANES = "port" + "ed/"
OLD_NPC_LEDGERS = tuple("npc_" + k for k in ("stats", "combat", "movement"))

ROOTS = ("src/", "3rd/", "tools/", "test/")

# What configs/<world>/ still holds after the move: the world's tables.
TABLE = re.compile(r"^([\w.*+-]*\.(bin|memberpack|order|pack|revision)|config_\*)$")

# path glob -> why the file may name the old places
ALLOW = {
    "tools/check_old_paths.py": "the check itself (its patterns are built, never spelled)",
    "tools/test_check_old_paths.py": "the check's test (its fixtures are built, never spelled)",
    "tools/scripts_move.py": "the move tool: it reads the old layout to move it",
    "tools/test_scripts_move.py": "the move tool's test: old-layout fixtures are its input",
    "tools/organize_data/**": "organize's recorded answers and tables (data: rewritten by the move at apply)",
    "tools/perf/results/**": "recorded perf run logs (history)",
    "test/quests/orchestrator/vm/backup/**": "recorded orchestrator backups and content patches (history)",
    "test/quests/orchestrator/vm/seam/**": "recorded seam triage results (history)",
    "test/quests/orchestrator/matthew-mbp-m4/reports/sample_tools/**":
        "an archived report's helper scripts, written against an osrs239 tree (history)",
    "tools/zuk_glyph/world.ini": "a recorded boot manifest (data: the move rewrites its two lines at apply)",
    "tools/save_old_ids.py": "writes a migration record from the deleted ledgers, read from content history at a fixed commit",
    "tools/quest_gate/PARITY.tsv": "the recorded parity ledger: each row's notes are as written then (data)",
    "**/*.md": "documents: history and how-tos, rewritten by the move at apply",
}

# The files PK8 and PK11 still own: they change them before the move is applied.
# EMPTIED AT THE APPLY: once those packages are in and the move is applied, this
# list is empty and every line it held is fixed or failed.
PENDING = (
)


def glob_match(path, pattern):
    """fnmatch, where `**/` also matches no folder and `*` stops at a slash."""
    rx = ""
    i = 0
    while i < len(pattern):
        if pattern.startswith("**/", i):
            rx += "(?:.*/)?"
            i += 3
        elif pattern.startswith("**", i):
            rx += ".*"
            i += 2
        elif pattern[i] == "*":
            rx += "[^/]*"
            i += 1
        elif pattern[i] == "?":
            rx += "[^/]"
            i += 1
        else:
            rx += re.escape(pattern[i])
            i += 1
    return re.fullmatch(rx, path) is not None


def worlds(content):
    pack = os.path.join(content, "pack")
    assert os.path.isdir(pack), "%s: no pack/ folder (--content names the content tree)" % content
    return sorted(d for d in os.listdir(pack) if os.path.isdir(os.path.join(pack, d)))


def patterns(world_names):
    w = "|".join(re.escape(x) for x in sorted(set(world_names), key=len, reverse=True))
    ledgers = "|".join(OLD_NPC_LEDGERS)
    two_parts = r"|[\"']server[\"']\s*[,/]\s*[\"']%s[\"']"
    old_server = re.compile(
        re.escape(OLD_SERVER) + r"(?![\w])" + two_parts % "scripts"
        # (not a half's own pack.stamp / pack.state: `gen/<n>/server/pack.stamp`)
        + r"|(?<![\w.-])" + re.escape(OLD_SERVER_PACK) + r"(?![\w.])" + two_parts % "pack"
        # `<ns>.alloc` as a file: not `Buffer.alloc(...)` or a struct's `.alloc[i]`.
        + r"|[\w%*>})\"'/]" + re.escape(OLD_LEDGER) + r"(?![\w(\[])"
        + r"|(?<![\w.-])" + re.escape(OLD_LANES)
        # A membership file named by a world, a make variable or a glob (prose
        # spelling `pack/<rev>/<ns>.server` describes; it reads nothing).
        + r"|(?<![\w.-])pack/(?:%s|osrs\d+|\$\(\w+\)|\*)/[^\s'\"`]*\.(?:client|server)(?![\w.])" % w
        # A lane's shape: pack/ or configs/ below a variable folder of a tree.
        + r"|(?:%s|\{\w*\}|<lane>)/(?:%s|\{\w*\})/(?:pack|configs)(?![\w])"
        + r"|\blane\w*\s*\+\s*['\"]/(?:pack|configs)/"
        # configs/<rev> by the revision's name.
        + r"|configs['\"]?\s*[,/+)]\s*[\w.]*(?:tree_rev|rev_name)\b"
        # An npc ledger folder: `<ledger>/...` or the folder name quoted alone.
        + r"|(?<![\w.-])(?:%s)/" % ledgers
        + r"|[\"'](?:%s)[\"']" % ledgers)
    configs = re.compile(r"(?<![\w.])configs/(?:%s|osrs\d+)/([\w.*+-]+)(/?)" % w)
    return old_server, configs


def line_hits(line, old_server, configs):
    """Whether a line names an old place."""
    if old_server.search(line):
        return True
    for m in configs.finditer(line):
        rest, slash = m.group(1), m.group(2)
        if slash or not TABLE.match(rest):
            return True
    return False


def repo_files(repo):
    out = subprocess.run(["git", "-C", repo, "ls-files", "-co", "--exclude-standard", "-z", "--"]
                         + list(ROOTS), stdout=subprocess.PIPE, check=True).stdout
    return sorted(set(p for p in out.decode("utf-8", "replace").split("\0") if p))


def scan(repo, files, world_names):
    """{path: [(line number, text)]} of every file's lines naming an old place."""
    old_server, configs = patterns(world_names)
    found = {}
    for rel in files:
        full = os.path.join(repo, rel)
        if not os.path.isfile(full):
            continue
        with open(full, "rb") as f:
            data = f.read()
        if b"\0" in data[:8192]:
            continue
        text = data.decode("utf-8", "replace")
        if not any(k in text for k in ("server", "configs", "pack", OLD_LEDGER, OLD_LANES, "npc_")):
            continue
        for n, line in enumerate(text.splitlines(), 1):
            if line_hits(line, old_server, configs):
                found.setdefault(rel, []).append((n, line.strip()))
    return found


def classify(path):
    """'allow', 'pending' or 'fail'."""
    if any(glob_match(path, g) for g in ALLOW):
        return "allow"
    if any(glob_match(path, g) for g in PENDING):
        return "pending"
    return "fail"


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--repo", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--content", default=None, help="default <repo>/OSRS-Content/osrs-content")
    ap.add_argument("--pending", action="store_true", help="list the PENDING files' lines too")
    args = ap.parse_args(argv)
    content = args.content or os.path.join(args.repo, "OSRS-Content", "osrs-content")
    files = repo_files(args.repo)
    found = scan(args.repo, files, worlds(content))
    counts = {"allow": 0, "pending": 0, "fail": 0}
    for path in sorted(found):
        kind = classify(path)
        counts[kind] += len(found[path])
        if kind == "fail" or (kind == "pending" and args.pending):
            for n, text in found[path]:
                print("%s:%d: %s%s" % (path, n, "(pending) " if kind == "pending" else "", text[:200]))
    stale = [g for g in ALLOW if not any(glob_match(p, g) for p in files)]
    for g in stale:
        print("check_old_paths: ALLOW %s matches no file: delete the entry" % g)
    fail_files = sum(1 for p in found if classify(p) == "fail")
    pend_files = sum(1 for p in found if classify(p) == "pending")
    print("check_old_paths: %d line(s) in %d file(s) name the old places; %d pending in %d file(s) "
          "(PK8/PK11); %d allowed; %d file(s) read"
          % (counts["fail"], fail_files, counts["pending"], pend_files, counts["allow"], len(files)))
    return 1 if counts["fail"] or stale else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
