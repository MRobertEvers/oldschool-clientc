#!/usr/bin/env python3
"""Every script source a pack's world lists is an input of that pack.

usage: check_script_pack_inputs.py <content root> <pack.manifest>...

The server checks a compiled pack against its sources at boot
(src/torirsserver/torirs_server_packcheck.c, report_listed_new): every file the
world's lists name -- script.packsources (.rs2, .constant), dbtable.packsources,
varp.packsources, varbit.packsources -- that no `input` or `unit` line of the
pack's manifest names is "new". A pack the compiler wrote is fresh by
definition, so a listed file the manifest does not list is a source the
compiler never read: the boot then calls a freshly built pack stale on every
start.

That happened on 2026-12-12: sscompile read `.varp` declarations from the first
`--sources` directory only, so the torirs world's own .varp files were in no
manifest, and every boot of a freshly built torirs pair printed "2 stale".

A manifest's world is the one whose pack revconfig puts sscompile's output in
the manifest's folder (`[sources] scripts`, tools/world_lists.py scripts_out).

Exit 0 when every pack lists all it should, 1 otherwise.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import world_lists  # noqa: E402

# The lists the boot's check reads, and what each may name.
LISTS = (("script", (".rs2", ".constant")), ("dbtable", (".dbtable",)),
         ("varp", (".varp",)), ("varbit", (".varbit",)))


def read_manifest(path):
    """{path from the content root} of every `input` and `unit` line."""
    listed = set()
    for line in open(path, encoding="utf-8", errors="replace"):
        words = line.split()
        if len(words) >= 2 and words[0] in ("input", "unit"):
            listed.add(words[-1])
    return listed


def manifest_world(content, manifest):
    """The world whose sscompile output folder holds `manifest`."""
    folder = os.path.relpath(os.path.dirname(os.path.abspath(manifest)),
                             os.path.abspath(content)).replace(os.sep, "/")
    found = [w for w in world_lists.worlds(content) if world_lists.scripts_out(content, w) == folder]
    if len(found) != 1:
        raise SystemExit("check_script_pack_inputs: %s: %d world(s) put sscompile's output in %s/"
                         % (manifest, len(found), folder))
    return found[0]


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    content = sys.argv[1]
    bad = 0
    for manifest in sys.argv[2:]:
        world = manifest_world(content, manifest)
        listed = read_manifest(manifest)
        named = []
        for kind, tails in LISTS:
            named += [p for p in world_lists.listed(content, world, kind) if p.endswith(tails)]
        missing = [p for p in named if p not in listed]
        print("%s: world %s, %d listed source(s), %d in the manifest, %d the boot would call new"
              % (manifest, world, len(named), len(listed), len(missing)))
        for rel in missing[:40]:
            print("   new  " + rel)
        bad += len(missing)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
