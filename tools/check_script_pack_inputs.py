#!/usr/bin/env python3
"""Every script source the server's boot would find under a pack's roots is an
input of that pack.

usage: check_script_pack_inputs.py <content root> <pack.manifest>...

The server checks a compiled pack against its sources at boot
(src/torirsserver/torirs_server_packcheck.c, walk_new_sources): it walks every
`root` line of the pack's manifest -- leaving out the `exclude` lines and the
other roots, and every sub-folder that holds `.revision` -- and calls each
`.rs2`, `.constant`, `.dbtable` and `.varp` file no `input` or `unit` line
names "new". A pack the compiler wrote is fresh by definition, so a file this
walk finds and the manifest does not list is a source the compiler never read:
the boot then calls a freshly built pack stale on every start.

That happened on 2026-12-12: sscompile read `.varp` declarations from the first
`--sources` directory only, so the torirs world's own
server/scripts/torirs/**/*.varp were in no manifest, and every boot of a
freshly built torirs pair printed "2 stale".

Exit 0 when every pack lists all it should, 1 otherwise.
"""
import os
import sys

SOURCES = (".rs2", ".constant", ".dbtable", ".varp")


def read_manifest(path):
    roots, excludes, listed = [], [], set()
    for line in open(path, encoding="utf-8", errors="replace"):
        words = line.split()
        if not words:
            continue
        if words[0] == "root" and len(words) >= 2:
            roots.append(words[-1])
        elif words[0] == "exclude" and len(words) >= 2:
            excludes.append(words[1])
        elif words[0] in ("input", "unit") and len(words) >= 2:
            listed.add(words[-1])
    return roots, excludes, listed


def under(rel, prefix):
    return rel == prefix or rel.startswith(prefix + "/")


def walk(content, root, skip):
    """The boot's walk: (rel path) of every script source under `root`."""
    out = []
    top = os.path.join(content, root)
    for dirpath, dirnames, filenames in os.walk(top):
        rel_dir = os.path.relpath(dirpath, content).replace(os.sep, "/")
        keep = []
        for d in sorted(dirnames):
            if d.startswith("."):
                continue
            rel = rel_dir + "/" + d
            if any(under(rel, s) for s in skip):
                continue
            if os.path.exists(os.path.join(dirpath, d, ".revision")):
                continue
            keep.append(d)
        dirnames[:] = keep
        for f in filenames:
            # A file the list replaces (`<official> -> <copy>`) is an
            # exclusion of one file, written like a folder's.
            if not f.startswith(".") and f.endswith(SOURCES) and \
                    not any(rel_dir + "/" + f == s for s in skip):
                out.append(rel_dir + "/" + f)
    return out


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    content = sys.argv[1]
    bad = 0
    for manifest in sys.argv[2:]:
        roots, excludes, listed = read_manifest(manifest)
        missing = []
        for root in roots:
            # The compiler's rule: every other root is an exclusion too, and
            # an exclusion never cancels the root it is.
            skip = [e for e in excludes + roots if e != root and not under(root, e)]
            missing += [rel for rel in walk(content, root, skip) if rel not in listed]
        print("%s: %d root(s), %d listed, %d source(s) the boot would call new"
              % (manifest, len(roots), len(listed), len(missing)))
        for rel in missing[:40]:
            print("   new  " + rel)
        bad += len(missing)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
