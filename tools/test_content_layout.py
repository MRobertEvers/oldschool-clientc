"""tools/content_layout.py and its C twin (3rd/rscache/src/rscache_treehome.{h,c})
held to one table of cases: 3rd/rscache/test/treehome_cases.tsv.

    python3 tools/test_content_layout.py [--c-test <test_treehome binary>]

Checks every row against content_layout; that every public function of
content_layout but worlds() (which reads a directory) has rows, so a function
added on one side is a function the table, and so the C twin, must answer; and,
given --c-test, runs the C test on the same table.
"""

import argparse
import inspect
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import content_layout as layout  # noqa: E402

TABLE = os.path.join(HERE, "..", "3rd", "rscache", "test", "treehome_cases.tsv")
NOT_IN_TABLE = {"worlds"}


def arg(v):
    return "" if v == "~" else v


def call(func, a, b, c):
    fn = getattr(layout, func)
    if func == "split":
        worlds = [] if b == "~" else b.split(",")
        got = fn(arg(a), worlds)
        return "None" if got is None else "|".join(got)
    if func == "is_dump":
        return "1" if fn(arg(a)) else "0"
    args = [arg(x) for x in (a, b, c) if x != "-"]
    return fn(*args)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--c-test", help="the test_treehome binary: run it on the same table")
    opts = ap.parse_args()

    rows = []
    with open(TABLE, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            assert len(parts) == 5, "%s:%d: %d columns" % (TABLE, n, len(parts))
            rows.append((n, parts))

    failures = 0
    for n, (func, a, b, c, want) in rows:
        try:
            got = call(func, a, b, c)
        except AssertionError:
            got = "!assert"
        if got != want:
            failures += 1
            print("FAIL treehome_cases.tsv:%d %s(%s, %s, %s): got %r, want %r" % (n, func, a, b, c, got, want))

    public = {name for name, fn in inspect.getmembers(layout, inspect.isfunction)
              if not name.startswith("_") and fn.__module__ == layout.__name__}
    tabled = {parts[0] for _, parts in rows}
    for name in sorted(public - NOT_IN_TABLE - tabled):
        failures += 1
        print("FAIL content_layout.%s has no rows in the table (and so no C twin checked)" % name)
    for name in sorted(tabled - public):
        failures += 1
        print("FAIL the table names %s, which content_layout does not have" % name)

    print("content_layout: %d rows, %d functions, %d failures" % (len(rows), len(tabled), failures))

    if opts.c_test:
        # Absolute (Windows does not start a relative path spelled with /).
        r = subprocess.run([os.path.abspath(opts.c_test), TABLE])
        if r.returncode != 0:
            failures += 1
            print("FAIL the C twin (%s) disagrees with the table" % opts.c_test)

    if failures:
        sys.exit(1)
    print("ok")


if __name__ == "__main__":
    main()
