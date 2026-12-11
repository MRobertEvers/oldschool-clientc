#!/usr/bin/env python3
"""Gate for tools/pack_names_migrate.py: compiled scripts before and after.

    python3 tools/pack_names_compare_scripts.py BEFORE_DIR AFTER_DIR \
        [--vars VARS.tsv] [--ids IDS.tsv]

BEFORE_DIR and AFTER_DIR are sscompile `--out` directories (`blobs/`,
`scripts.pack`) of the tree before and after the migration, compiled from the
same path (a symlink both are reached through) so the source paths agree.
A blob that differs is compared again with every old var spelling in the
before blob replaced by its new one (`--vars`, the `--report-vars` file of
pack_names_migrate.py): a var name a string literal quotes is the only
difference allowed. Prints the counts; exits 1 on a script that still
differs, or a script set that differs.
"""
import re
import sys
from pathlib import Path


def main() -> int:
    args = sys.argv[1:]
    vars_tsv = None
    if "--vars" in args:
        i = args.index("--vars")
        vars_tsv = Path(args[i + 1])
        del args[i:i + 2]
    before, after = Path(args[0]), Path(args[1])
    renames = {}
    if vars_tsv:
        for line in vars_tsv.read_text().splitlines():
            cols = line.split("\t")
            if len(cols) >= 3:
                renames[cols[1].encode()] = cols[2].encode()
    token = re.compile(rb"(?<![A-Za-z0-9_])(?:varp|varb|varc)\d+_[A-Za-z0-9_]+")
    pack_b = (before / "scripts.pack").read_text()
    pack_a = (after / "scripts.pack").read_text()
    if pack_b != pack_a:
        print("scripts.pack differs: script ids or names moved")
        return 1
    ids = sorted(int(p.name) for p in (before / "blobs").iterdir())
    same = names_only = differ = 0
    for i in ids:
        b = (before / "blobs" / str(i)).read_bytes()
        a = (after / "blobs" / str(i)).read_bytes()
        if a == b:
            same += 1
            continue
        if token.sub(lambda m: renames.get(m.group(0), m.group(0)), b) == a:
            names_only += 1
            continue
        differ += 1
        print(f"script {i} differs beyond var names: {b[:60]!r}")
    print(f"scripts: {len(ids)}; identical {same}; differ only by a var name in a string {names_only}; differ {differ}")
    return 1 if differ else 0


if __name__ == "__main__":
    sys.exit(main())
