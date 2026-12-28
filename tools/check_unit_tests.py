#!/usr/bin/env python3
"""The fast, self-contained unit tests, built and run with asserts on.

`make -C src check-unit-tests` runs this. Every target named in
tools/unit_tests.list is built at OPT=0 (no -DNDEBUG, so an assert in client
code can fire: several tests were green at the default OPT=1 only because
theirs could not) into its own object directory, never the shared ones, and
run one after another. One line per test that did not pass, then a total;
the exit status is non-zero when any failed.

Ten targets go to one make (--group): make takes most of a second to read the
makefile, which was six of the sixteen minutes when each target had a make of
its own. The client is built first, with --jobs, so that a group finds its
objects made; a group itself runs one target at a time. When a group fails,
each of its targets is run again alone, and that run is the one that counts:
every red target is named by itself, with its own log, and hides no other. A
target that fails only in company is a failure too, of the group.

Why it exists: until 2026-12-02 nothing ran these. No make target depended on
them, no script called them, there is no CI, and twenty had rotted
(logs/taskq/fix_broken_tests/NOTES.md). A test nobody runs is not a test.

A test that reads a cache names it in the list (`needs=cache.osrs241`). The
tests open it relative to the checkout (`../cache.osrs241` from src/), so in a
worktree, which carries no caches, the cache is linked in from
UNIT_TESTS_CACHES (default: the main checkout) for the run and the link removed
afterwards; a cache present in neither place is a printed SKIP, not a failure.
Caches are only ever read.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
DEFAULT_LIST = ROOT / "tools" / "unit_tests.list"


def main_checkout() -> Path:
    """The main worktree's root: where the caches live when this is a worktree."""
    try:
        common = subprocess.run(
            ["git", "rev-parse", "--path-format=absolute", "--git-common-dir"],
            cwd=ROOT, capture_output=True, text=True, check=True,
        ).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ROOT
    return Path(common).parent


def read_list(path: Path) -> list[tuple[str, list[str]]]:
    tests: list[tuple[str, list[str]]] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        fields = line.split()
        needs: list[str] = []
        for field in fields[1:]:
            if not field.startswith("needs="):
                raise SystemExit(f"{path}: unknown field {field!r} on {fields[0]}")
            needs += [n for n in field[len("needs="):].split(",") if n]
        tests.append((fields[0], needs))
    return tests


def provide_caches(needs: list[str], caches: Path, linked: list[Path]) -> str | None:
    """Make every needed cache readable at ROOT/<name>; the reason it cannot, else None."""
    for name in needs:
        here = ROOT / name
        if here.exists():
            continue
        there = caches / name
        if not there.is_dir():
            return f"{name} is in neither {ROOT} nor UNIT_TESTS_CACHES={caches}"
        if here.is_symlink():  # a dangling link of ours from a killed run
            here.unlink()
        here.symlink_to(there, target_is_directory=True)
        linked.append(here)
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--list", type=Path, default=DEFAULT_LIST)
    parser.add_argument("--obj-base", default=os.environ.get("UNIT_TESTS_OBJ_BASE", "build_unit_tests"))
    parser.add_argument("--caches", type=Path,
                        default=Path(os.environ["UNIT_TESTS_CACHES"]) if os.environ.get("UNIT_TESTS_CACHES")
                        else None)
    parser.add_argument("--make", default=os.environ.get("MAKE", "make"))
    parser.add_argument("--jobs", type=int, default=int(os.environ.get("UNIT_TESTS_JOBS", "8")))
    parser.add_argument("--timeout", type=int, default=int(os.environ.get("UNIT_TESTS_TIMEOUT", "300")))
    parser.add_argument("--only", nargs="*", default=os.environ.get("UNIT_TESTS_ONLY", "").split() or None,
                        help="run just these targets from the list (or UNIT_TESTS_ONLY='a b')")
    parser.add_argument("--group", type=int, default=int(os.environ.get("UNIT_TESTS_GROUP", "10")),
                        help="how many targets one make is given (1: each its own)")
    args = parser.parse_args()

    if args.obj_base.startswith("build_opt") or args.obj_base in ("build", "build_es", "build_opt_es"):
        raise SystemExit(f"check-unit-tests: {args.obj_base} is a shared object directory; name one of its own")
    caches = (args.caches or main_checkout()).resolve()
    tests = read_list(args.list)
    if args.only:
        wanted = set(args.only)
        unknown = wanted - {t[0] for t in tests}
        if unknown:
            raise SystemExit(f"check-unit-tests: not in {args.list.name}: {' '.join(sorted(unknown))}")
        tests = [t for t in tests if t[0] in wanted]
    logs = SRC / args.obj_base / "unit_test_logs"
    logs.mkdir(parents=True, exist_ok=True)

    env = dict(os.environ)
    # Run from inside a make (the target), the outer make's flags would ride
    # into each sub-make through MAKEFLAGS: an OPT=1 there would undo OPT=0.
    for name in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL", "MAKEOVERRIDES"):
        env.pop(name, None)
    # The suite's own runs: no plugin or session state from the owner's shell.
    env["TORIRS_PLUGINS"] = "0"
    flavour = [
        f"OPT=0",
        f"PLATFORM_OBJ_BASE={args.obj_base}",
        f"PLATFORM_TARGET={args.obj_base}/torirs",
    ]

    verbose = bool(os.environ.get("UNIT_TESTS_VERBOSE"))

    def run_make(goals: list[str], log: Path, jobs: int, timeout: int) -> tuple[int | str, float]:
        """make's exit status for `goals` ("timeout" past it), and the seconds."""
        t0 = time.monotonic()
        with log.open("w", encoding="utf-8") as out:
            try:
                code: int | str = subprocess.run(
                    [args.make, "-C", str(SRC), "-k", f"-j{jobs}", *flavour, *goals],
                    stdout=out, stderr=subprocess.STDOUT, env=env, timeout=timeout,
                ).returncode
            except subprocess.TimeoutExpired:
                code = "timeout"
        return code, time.monotonic() - t0

    def report(name: str, code: int | str, spent: float, log: Path) -> None:
        why = f"timed out after {args.timeout} s" if code == "timeout" else f"exit {code}"
        failed.append(name)
        print(f"FAIL {name} ({why}, {spent:.0f} s): {log}", flush=True)

    failed: list[str] = []
    skipped: list[str] = []
    linked: list[Path] = []
    started = time.monotonic()
    try:
        runnable: list[str] = []
        for name, needs in tests:
            reason = provide_caches(needs, caches, linked)
            if reason:
                print(f"SKIP {name}: {reason}", flush=True)
                skipped.append(name)
            else:
                runnable.append(name)

        size = max(1, args.group)
        if len(runnable) > size:
            # Not a test: what it cannot build, the tests that need it report.
            code, spent = run_make([f"{args.obj_base}/torirs"], logs / "client.log", args.jobs, 3600)
            if verbose or code != 0:
                print(f"client built first: exit {code} ({spent:.0f} s): {logs / 'client.log'}", flush=True)

        for at in range(0, len(runnable), size):
            group = runnable[at:at + size]
            if len(group) == 1:
                log = logs / f"{group[0]}.log"
                code, spent = run_make(group, log, args.jobs, args.timeout)
                if code != 0:
                    report(group[0], code, spent, log)
                elif verbose:
                    print(f"pass {group[0]} ({spent:.1f} s)", flush=True)
                continue

            group_log = logs / f"group_{at // size + 1:02d}.log"
            code, spent = run_make(group, group_log, 1, args.timeout * len(group))
            if code == 0:
                if verbose:
                    print(f"pass {' '.join(group)} ({spent:.1f} s)", flush=True)
                continue
            red = len(failed)
            for name in group:
                log = logs / f"{name}.log"
                code, spent = run_make([name], log, args.jobs, args.timeout)
                if code != 0:
                    report(name, code, spent, log)
                elif verbose:
                    print(f"pass {name} ({spent:.1f} s, alone)", flush=True)
            if len(failed) == red:
                failed.append(f"group {at // size + 1}")
                print(f"FAIL group {at // size + 1}: {' '.join(group)}: one of them fails when they run in "
                      f"one make, and each passes alone: {group_log}", flush=True)
    finally:
        for link in linked:
            if link.is_symlink():
                link.unlink()

    total = time.monotonic() - started
    passed = len(runnable) - sum(1 for name in failed if name in runnable)
    print(f"check-unit-tests: {passed} passed, {len(failed)} failed, {len(skipped)} skipped "
          f"of {len(tests)} in {total:.0f} s (OPT=0, {args.obj_base})")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
