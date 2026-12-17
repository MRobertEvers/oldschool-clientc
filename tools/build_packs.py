#!/usr/bin/env python3
"""Build every server pack: `make -C src torirsserver-packs` runs this.

    build_packs.py --sscompile BIN --cachepack BIN --content DIR --revconfig FILE --out DIR
                   [--servpack-out DIR]
                   [--full] [--verbose] [--explain FILE]

In parallel: the script pack and the server pack.
There is no id-allocation step: our names' ids are computed from
`pack/<world>/<ns>.pack` by every reader (rscache_nameids.h). Each pack is
incremental (docs/serverpack.md), so a build with nothing to do costs a
fraction of a second and there is no separate freshness check to run first.

Every tool's output is printed in full, in order, under a header naming the
pack: nothing is cut to a last line. Each tool prints one line per unit it
rebuilt and why, and writes every unit's line to `pack.log` beside its pack.
The last line is the summary with each step's wall time. `--explain FILE`
asks sscompile why that file's unit in the script pack is (or is not) stale,
and builds nothing.

Exit status: 0 when every step succeeded, else 1.
"""

import argparse
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import content_layout  # noqa: E402  (tools/content_layout.py)


def run(name, command):
    started = time.monotonic()
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    return name, command, process, started


def finish(job):
    name, command, process, started = job
    output, _ = process.communicate()
    return name, process.returncode, output.decode("utf-8", "replace"), time.monotonic() - started


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--sscompile", required=True)
    ap.add_argument("--cachepack", required=True)
    ap.add_argument("--content", required=True)
    ap.add_argument("--revconfig", required=True,
                    help="the world's pack revconfig (pack/<world>/pack_revconfig_<world>.ini): "
                         "its script.packsources and the world the server pack packs")
    ap.add_argument("--out", required=True, help="the script pack's directory")
    ap.add_argument("--servpack-out", help="the server pack (default <content>/build/serverpack)")
    ap.add_argument("--defaults", choices=("warn", "error"), default="warn",
                    help="a record leaving a server field to a default: warn, or refuse the pack")
    ap.add_argument("--full", action="store_true", help="recompile and repack every unit")
    ap.add_argument("--verbose", action="store_true", help="print every unit's line")
    ap.add_argument("--explain", help="why is this file's unit stale? builds nothing")
    args = ap.parse_args()
    # The tools run as given, and Windows' CreateProcess finds no relative path
    # written with '/' ("src/build_win64_opt/sscompile.exe": WinError 2, where
    # the same path with '\' runs). Absolute, normalized: the same everywhere.
    args.sscompile = os.path.abspath(args.sscompile)
    args.cachepack = os.path.abspath(args.cachepack)

    # What the world compiles is what its list names (script.packsources
    # beside its pack revconfig): nothing is walked, and no folder is found by
    # a revision's name.
    args.revconfig = os.path.abspath(args.revconfig)
    if not os.path.isfile(args.revconfig):
        print("build_packs: %s: no pack revconfig" % args.revconfig, file=sys.stderr)
        return 1
    sources = os.path.join(os.path.dirname(args.revconfig), "script.packsources")

    def sscompile(*extra):
        return [args.sscompile, "--sources", sources, "--out", args.out,
                "--content-root", args.content] + list(extra)

    if args.explain:
        print("== script pack -> %s" % args.out, flush=True)
        return 1 if subprocess.call(sscompile("--explain", args.explain)) else 0

    started = time.monotonic()
    timings = []
    extra = (["--full"] if args.full else []) + (["--verbose"] if args.verbose else [])
    os.makedirs(args.out, exist_ok=True)
    jobs = [run("script pack -> %s" % args.out, sscompile(*extra))]
    servpack = [args.cachepack, "pack", "--revconfig", args.revconfig, "--server-only",
                "--defaults=" + args.defaults]
    if args.servpack_out:
        servpack += ["--server-out", args.servpack_out]
    if args.full:
        servpack += ["--force"]
    # Without --servpack-out cachepack writes the tree's own place for it.
    jobs.append(run("server pack -> %s" % (args.servpack_out or
                                           os.path.join(args.content, content_layout.server_pack())),
                    servpack))

    failed = []
    for job in jobs:
        name, returncode, output, elapsed = finish(job)
        print("== %s" % name, flush=True)
        sys.stdout.write(output)
        if output and not output.endswith("\n"):
            sys.stdout.write("\n")
        timings.append((name.split(" -> ")[0], elapsed))
        if returncode != 0:
            failed.append(name)
            print("== %s: FAILED (exit %d)" % (name, returncode), flush=True)
    summary = ", ".join("%s %.2fs" % (label, seconds) for label, seconds in timings)
    print("== packs: %s [%s; wall %.2fs]"
          % ("FAILED: " + "; ".join(failed) if failed else "ok", summary,
             time.monotonic() - started), flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
