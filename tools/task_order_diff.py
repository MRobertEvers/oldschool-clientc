#!/usr/bin/env python3
"""Compare two order traces (src/task/task_order.h), or two directories of them.

    python3 tools/task_order_diff.py <a> <b> [--exact] [--ignore PREFIX ...]

A trace is <run>.tsv or <run>.tsv.gz: turn, runner, result, name. Four answers a
run, the strictest last:

    main    the tasks and scripts that ended on the main queue, in order
    landing the changes that landed or were dropped, in order
    loads   for each turn, which tasks ended on the other queues (in any order)
    steps   every line

Exit 0: the first three are the same for every run (with --exact, all four).
--ignore leaves out the tasks whose name begins with PREFIX: what the two builds
do not both have.
"""
import argparse
import collections
import gzip
import os
import sys

ENDS = ("done", "dropped", "error")


def read(path, ignore):
    opener = gzip.open if path.endswith(".gz") else open
    with opener(path, "rt", encoding="latin-1") as f:
        for line in f:
            row = tuple(line.rstrip("\n").split("\t", 3))
            if not row[3].startswith(ignore):
                yield row


def views(path, ignore):
    main, landing, steps = [], [], []
    loads = collections.defaultdict(collections.Counter)
    for row in read(path, ignore):
        turn, runner, result, name = row
        steps.append(row)
        if result not in ENDS:
            continue
        if runner == "main":
            main.append(row)
        elif runner == "landing":
            landing.append(row)
        else:
            loads[turn][name] += 1
    return {
        "main": main,
        "landing": landing,
        "loads": sorted(((int(t), sorted(c.items())) for t, c in loads.items())),
        "steps": steps,
    }


def first_difference(a, b):
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return i, x, y
    i = min(len(a), len(b))
    return i, a[i] if i < len(a) else None, b[i] if i < len(b) else None


def traces(path):
    if not os.path.exists(path):
        sys.exit(f"{path}: not there")
    if not os.path.isdir(path):
        return {"": path}
    return {n.split(".tsv")[0]: os.path.join(path, n) for n in os.listdir(path) if ".tsv" in n}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--exact", action="store_true")
    ap.add_argument("--ignore", nargs="*", default=[])
    args = ap.parse_args()
    a, b = traces(args.a), traces(args.b)
    bad = sorted(a.keys() ^ b.keys()) if os.path.isdir(args.a) else []
    for name in bad:
        print(f"{name}: in one of them only")
    for name in sorted(a.keys() & b.keys()):
        va, vb = (views(p[name], tuple(args.ignore)) for p in (a, b))
        out = []
        for view in ("main", "landing", "loads", "steps"):
            same = va[view] == vb[view]
            out.append(f"{view} {'same' if same else 'DIFFERS'} ({len(va[view])})")
            if not same and (view != "steps" or args.exact):
                bad.append(name)
        print(f"{name or args.a}: " + ", ".join(out))
        for view in ("main", "landing", "loads", "steps"):
            if va[view] != vb[view]:
                i, x, y = first_difference(va[view], vb[view])
                print(f"    {view} from {i}: {str(x)[:150]}\n    {' ' * len(view)}   and {str(y)[:150]}")
                break
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
