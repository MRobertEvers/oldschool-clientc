#!/usr/bin/env python3
"""Write port/save_old_ids.compack: the frozen record of what OUR numeric ids
meant before names (docs/PACK_REVCONFIG.md, "Names, not ids, on disk").

A save written before the renames holds some records by number ([varps]
7501 = 1). Jagex's numbers are still the cache's; ours were handed out by the
deleted ledgers (pack/<ns>.alloc, the root's and each lane's) and now live in
the server-only band, so nothing else says what 7501 was. This reads those
ledgers once, from the content history at their last commit, and writes one
`<kind> <id>=<name>` line per id of ours for every kind a save can hold by
number. It is a migration record, not a name table: only the numeric-save
path reads it (torirs_server_save.c save_id_direct, which --migrate-saves and
the login-time conversion both use), never the packer or the compiler.

    python3 tools/save_old_ids.py --content-git <osrs-content checkout> \\
        --rev 34d45c9646 --out <content>/port/save_old_ids.compack
"""
import argparse
import re
import subprocess
import sys

# The kinds whose ids a save can hold by number (torirs_server_save.c:
# ToriRSServer_SaveId callers): [varps] keys, inventory sections and their
# obj lines and item vars, and the house's dbrow rooms. enum, struct, param
# and dbtable are never a save's key.
KINDS = ("varp", "inv", "obj", "dbrow")
LINE = re.compile(r"^(\d+)=(\S+)")


def git(repo, *args):
    return subprocess.run(["git", "-C", repo, *args], capture_output=True, text=True,
                          check=True).stdout


def ledgers(repo, rev, kind):
    files = git(repo, "ls-tree", "-r", "--name-only", rev).split("\n")
    # The root's ledger and each of the (since removed) content lanes'
    # `<dir>/<lane>/pack/<kind>.alloc`, as they stood at --rev; at the
    # recorded rev (34d45c9646) this is the same set the lane-named pattern
    # selected.
    want = re.compile(r"^osrs-content/([^/]+/[^/]+/)?pack/%s\.alloc$" % re.escape(kind))
    return sorted(f for f in files if want.match(f))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--content-git", required=True)
    ap.add_argument("--rev", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    full = git(a.content_git, "rev-parse", a.rev).strip()
    out = ["// Our numeric ids before names: a MIGRATION RECORD, not a name table.",
           "// Generated once by tools/save_old_ids.py from the last ledgers (pack/<ns>.alloc,",
           "// root and lanes) at OSRS-Content %s. Read only by the numeric-save" % full[:10],
           "// path (a save written before names: --migrate-saves and the login-time",
           "// conversion); never by the packer or the compiler. `<kind> <old id>=<name>`.",
           "// A number in a save that neither the cache's index nor this table names is kept.",
           "// Never edit or extend it: new records have no numbers on disk."]
    total = 0
    for kind in KINDS:
        ids = {}
        for path in ledgers(a.content_git, full, kind):
            for n, raw in enumerate(git(a.content_git, "show", "%s:%s" % (full, path)).split("\n"), 1):
                m = LINE.match(raw.strip())
                if not m:
                    continue
                i, name = int(m.group(1)), m.group(2)
                if i in ids and ids[i][0] != name:
                    sys.exit("%s:%d: %s %d is %s here and %s in %s" % (path, n, kind, i, name, *ids[i]))
                ids.setdefault(i, (name, path))
        for i in sorted(ids):
            out.append("%s %d=%s" % (kind, i, ids[i][0]))
        total += len(ids)
        print("%s: %d id(s)" % (kind, len(ids)))
    with open(a.out, "w") as f:
        f.write("\n".join(out) + "\n")
    print("wrote %d line(s) to %s" % (total, a.out))


if __name__ == "__main__":
    main()
