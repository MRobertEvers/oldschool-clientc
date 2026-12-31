#!/usr/bin/env python3
"""Every param, varp or varbit id the engine pins is the id every world gives it.

The client has no names for params, varps or varbits, so a key it reads is a
`#define` in C. Ids are per world: each world's pack/<world>/<type>.pack pins
them. A world whose table moved a name, or gave the id to another name, makes
the client read someone else's value with nothing to say so (zbuffer_model was
2730 in the engine and 3096 in torirs_extras, and the QBD lost its z-buffer).

A pinned constant says what it is on its own line:

    #define TORIRS_PARAM_ZBUFFER_MODEL 3096 /* engine-id param zbuffer_model */

This reads every such line in the tracked .c/.h files under src/ and 3rd/, and
every world's table of that type, and fails when
    a world names it at another id, or bare (server-only: the client never sees it)
    a world pins the id to another name
    no world names it (a misspelt name checks nothing)
A world that names neither the name nor the id is fine: it does not have it.

    python3 tools/check_engine_ids.py [--repo .] [--content OSRS-Content/osrs-content]

Exit 1 on any failure, 2 when no annotated constant is found.
"""

import argparse
import os
import re
import subprocess
import sys

TYPES = ("param", "varp", "varbit")
DEFINE = re.compile(
    r"^\s*#define\s+(\w+)\s+(\d+)\s*/\*\s*engine-id\s+(\w+)\s+(\w+)\s*\*/")


def constants(repo):
    """[(path, line, macro, id, type, name)] for every annotated #define."""
    out = subprocess.run(["git", "-C", repo, "ls-files", "-z", "--", "src", "3rd"],
                         capture_output=True, check=True).stdout.decode("utf-8")
    found = []
    for rel in out.split("\0"):
        if not rel.endswith((".c", ".h")):
            continue
        try:
            with open(os.path.join(repo, rel), encoding="utf-8", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        if "engine-id" not in text:
            continue
        for n, line in enumerate(text.splitlines(), 1):
            m = DEFINE.match(line)
            if m:
                found.append((rel, n, m.group(1), int(m.group(2)), m.group(3), m.group(4)))
    return found


def read_table(path):
    """({name: id or None for bare}, {id: name}) from one pack/<world>/<type>.pack."""
    names, ids = {}, {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            line = raw.strip()
            if not line or line.startswith((";", "#", "//")):
                continue
            line = re.split(r"\s//", line, maxsplit=1)[0].strip()
            if "=" in line:
                left, right = line.split("=", 1)
                left, right = left.strip(), right.strip()
                if left.isdigit():
                    names[right] = int(left)
                    ids[int(left)] = right
                    continue
            names[line] = None
    return names, ids


def check(repo, content):
    consts = constants(repo)
    if not consts:
        print("check_engine_ids: no `engine-id` constant found under src/ or 3rd/")
        return 2
    pack = os.path.join(content, "pack")
    worlds = sorted(w for w in os.listdir(pack) if os.path.isdir(os.path.join(pack, w)))
    tables = {}
    failures = 0
    for rel, n, macro, ident, typ, name in consts:
        where = "%s:%d %s" % (rel, n, macro)
        if typ not in TYPES:
            print("FAIL %s: type `%s` is not one of %s" % (where, typ, ", ".join(TYPES)))
            failures += 1
            continue
        named_by = []
        for w in worlds:
            path = os.path.join(pack, w, typ + ".pack")
            if not os.path.isfile(path):
                continue
            if path not in tables:
                tables[path] = read_table(path)
            names, ids = tables[path]
            table = "pack/%s/%s.pack" % (w, typ)
            if name in names:
                named_by.append(w)
                if names[name] is None:
                    print("FAIL %s = %d: %s names %s bare (server-only), so the client "
                          "never sees it" % (where, ident, table, name))
                    failures += 1
                elif names[name] != ident:
                    print("FAIL %s = %d: %s pins %s at %d" % (where, ident, table, name, names[name]))
                    failures += 1
            if ident in ids and ids[ident] != name:
                print("FAIL %s = %d (%s): %s gives %d to %s" % (where, ident, name, table, ident, ids[ident]))
                failures += 1
        if not named_by:
            print("FAIL %s: no world's %s.pack names %s" % (where, typ, name))
            failures += 1
        else:
            print("ok   %s = %d %s %s (%s)" % (where, ident, typ, name, ", ".join(named_by)))
    print("check_engine_ids: %d constant(s), %d failure(s)" % (len(consts), failures))
    return 1 if failures else 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--repo", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    ap.add_argument("--content", default=None, help="default <repo>/OSRS-Content/osrs-content")
    a = ap.parse_args(argv)
    content = a.content or os.path.join(a.repo, "OSRS-Content", "osrs-content")
    if not os.path.isdir(os.path.join(content, "pack")):
        print("check_engine_ids: no pack/ folder in %s" % content)
        return 2
    return check(a.repo, content)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
