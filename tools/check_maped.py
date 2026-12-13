#!/usr/bin/env python3
"""The map editor's and editor server's test table, built once and run at once.

`make -C src check-maped` runs this (`check-maped-fast` for the tier that needs
no cache and no world build). It

  1. builds what the tests share in ONE make call (`check-maped-build`: the
     client's objects, sscompile, the server's objects, torirsmaped, ...), so
     no two tests race to build the same object;
  2. runs every test target of the tier as its own `make <target>`, all at
     once, each with a temp directory (TMPDIR / TMP / TEMP) and, if it asks
     for them, a block of ports of its own;
  3. reads each log for its rc, its check counts and its FAIL lines, compares
     them with tools/check_maped.expect, prints one row per target, and exits
     non-zero on anything the expectations do not say.

Why: the table is ~85 independent programs. Run one after another they took
well over an hour per platform; nothing in them needs the others, so the wall
time is the slowest one. A test that fails only when run beside the others is
a test bug (a shared path, a fixed port), fixed in the test, not hidden by
running it alone.

The expectations file says, per target and platform, pass / skip / absent or
the known failure: every FAIL line expected (fnmatch patterns), lines that may
fail (flaky), and text the log must contain (a crash or a compile error). A
known failure that changes shape -- a new FAIL line, an expected one gone, a
crash instead of a check -- is unexpected, and so is a known failure that now
passes: update the file in the same change.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import fnmatch
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from free_ports import LOW as FREE_PORTS_LOW, bindable  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
DEFAULT_EXPECT = ROOT / "tools" / "check_maped.expect"
TIERS = ("fast", "full", "slow")
PLATFORMS = ("linux", "windows")


def this_platform() -> str:
    return "windows" if os.name == "nt" else "linux"


@dataclass
class Expect:
    kind: str = "pass"                # pass | skip | absent | fail
    fails: list[str] = field(default_factory=list)    # FAIL line patterns that must appear
    flaky: list[str] = field(default_factory=list)    # FAIL line patterns that may appear
    logs: list[str] = field(default_factory=list)     # text the log must contain


@dataclass
class Target:
    name: str
    tier: str
    ports: bool = False
    timeout: float = 0.0                              # timeout=<s>: its own limit (0: --timeout)
    args: list[str] = field(default_factory=list)     # extra make arguments
    expect: dict[str, Expect] = field(default_factory=dict)


def parse_expect(path: Path) -> list[Target]:
    """Read tools/check_maped.expect (format documented at its top)."""
    targets: list[Target] = []
    for lineno, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not raw.strip() or raw.lstrip().startswith("#"):
            continue
        where = f"{path.name}:{lineno}"
        if not raw[0].isspace():
            words = raw.split()
            if len(words) < 2 or words[1] not in TIERS:
                sys.exit(f"{where}: want '<target> <tier> [ports] [make args]', tier one of {TIERS}")
            t = Target(words[0], words[1])
            for w in words[2:]:
                if w == "ports":
                    t.ports = True
                elif w.startswith("timeout="):
                    t.timeout = float(w[len("timeout="):])
                else:
                    t.args.append(w)
            targets.append(t)
            continue
        if not targets:
            sys.exit(f"{where}: an indented line before any target")
        words = raw.split(None, 2)
        if len(words) < 2:
            sys.exit(f"{where}: want '<all|linux|windows> <pass|skip|absent|fail|flaky|log> [text]'")
        plats = PLATFORMS if words[0] == "all" else (words[0],)
        if any(p not in PLATFORMS for p in plats):
            sys.exit(f"{where}: unknown platform {words[0]!r}")
        kind = words[1]
        text = words[2].strip() if len(words) > 2 else ""
        for p in plats:
            e = targets[-1].expect.setdefault(p, Expect())
            if kind in ("pass", "skip", "absent"):
                e.kind = kind
            elif kind in ("fail", "flaky", "log"):
                if not text:
                    sys.exit(f"{where}: '{kind}' needs the text")
                e.kind = "fail"
                {"fail": e.fails, "flaky": e.flaky, "log": e.logs}[kind].append(text)
            else:
                sys.exit(f"{where}: unknown kind {kind!r}")
    return targets


# ---- reading a log ---------------------------------------------------------

COUNT_RES = [
    # "<name>: 323 checks, 0 failed", "live-reload: 111 checks, 0 failed",
    # "accounts_test: 193 checks, 0 failures"
    re.compile(r"\b(\d+) checks?,\s*(\d+) (?:failed|failures?)\b"),
    # "1098 checks passed"
    re.compile(r"\b(\d+) checks passed\b()"),
    # "600 squares compared against the cache, 0 failed", "5926 files checked, 0 failed"
    re.compile(r"\b(\d+) (?:squares compared against the cache|files checked),\s*(\d+) failed\b"),
]
FAIL_RE = re.compile(r"^(?:[\w./-]+:\s*)?\bFAIL\b:?\s*(.*)$")
LOC_RE = re.compile(r"^[\w./-]+\.(?:c|h|sh|py):\d+:\s*")


def read_counts(text: str) -> tuple[int, int]:
    checks = failed = 0
    for line in text.splitlines():
        for rx in COUNT_RES:
            m = rx.search(line)
            if m:
                checks += int(m.group(1))
                failed += int(m.group(2) or 0)
                break
    return checks, failed


def normalise_fail(text: str, objdir: str) -> str:
    text = LOC_RE.sub("", text.strip())
    if objdir:
        text = text.replace(objdir, "<obj>")
    return " ".join(text.split())


def read_fails(text: str, objdir: str) -> list[str]:
    out: list[str] = []
    for line in text.splitlines():
        s = line.strip()
        if s.startswith(("gcc ", "cc ", "make", "mingw32-make")):
            continue
        m = FAIL_RE.match(s)
        if m:
            n = normalise_fail(m.group(1), objdir)
            if n and n not in out:
                out.append(n)
    return out


# ---- running ---------------------------------------------------------------

@dataclass
class Result:
    target: Target
    rc: int = 0
    seconds: float = 0.0
    checks: int = 0
    failed: int = 0
    fails: list[str] = field(default_factory=list)
    verdict: str = ""        # pass | known-fail | skip | UNEXPECTED
    why: str = ""
    log: Path | None = None


def make_command(args: argparse.Namespace) -> list[str]:
    make = args.make or os.environ.get("MAKE") or ("mingw32-make" if os.name == "nt" else "make")
    cmd = [make, "-C", str(SRC)]
    if os.name == "nt" and not any(a.startswith("CC=") for a in args.make_arg):
        cmd.append("CC=gcc")
    if args.obj_base:
        cmd.append(f"PLATFORM_OBJ_BASE={args.obj_base}")
    cmd += args.make_arg
    return cmd


def clean_env() -> dict[str, str]:
    """The environment without the parent make's jobserver: each sub-make is its own."""
    env = dict(os.environ)
    for k in ("MAKEFLAGS", "MFLAGS", "MAKELEVEL", "MAKEOVERRIDES", "GNUMAKEFLAGS"):
        env.pop(k, None)
    return env


def kill_tree(proc: subprocess.Popen) -> None:
    if os.name == "nt":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass


_running: set[subprocess.Popen] = set()
_running_lock = threading.Lock()


def run_logged(cmd: list[str], env: dict[str, str], log: Path, timeout: float) -> tuple[int, float]:
    start = time.monotonic()
    with open(log, "wb") as f:
        f.write(("$ " + " ".join(cmd) + "\n").encode())
        f.flush()
        kw = {"start_new_session": True} if os.name != "nt" else {}
        proc = subprocess.Popen(cmd, cwd=str(ROOT), env=env, stdout=f, stderr=subprocess.STDOUT,
                                stdin=subprocess.DEVNULL, **kw)
        with _running_lock:
            _running.add(proc)
        try:
            rc = proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            kill_tree(proc)
            proc.wait()
            f.write(f"\ncheck_maped: TIMEOUT after {timeout:.0f} s, killed\n".encode())
            rc = 124
        finally:
            with _running_lock:
                _running.discard(proc)
    return rc, time.monotonic() - start


def judge(r: Result, e: Expect, text: str) -> None:
    skipped = "SKIPPED" in text
    if e.kind == "pass":
        if r.rc == 0 and not r.failed:
            r.verdict = "pass"
        else:
            r.verdict, r.why = "UNEXPECTED", "failed; expected pass"
        return
    if e.kind == "skip":
        if r.rc == 0 and skipped:
            r.verdict = "skip"
        else:
            r.verdict, r.why = "UNEXPECTED", "expected SKIPPED"
        return
    # A known failure.
    unmatched = [f for f in r.fails if not any(fnmatch.fnmatchcase(f, p) for p in e.fails + e.flaky)]
    missing = [p for p in e.fails if not any(fnmatch.fnmatchcase(f, p) for f in r.fails)]
    absent_logs = [s for s in e.logs if s not in text]
    only_flaky = not e.fails and not e.logs
    if r.rc == 0 and not r.failed:
        if only_flaky:
            r.verdict = "pass"
        else:
            r.verdict, r.why = "UNEXPECTED", "now passes: update tools/check_maped.expect"
        return
    problems = []
    if unmatched:
        problems.append("new FAIL: " + " | ".join(unmatched[:3]) + (" ..." if len(unmatched) > 3 else ""))
    if missing:
        problems.append("expected FAIL gone: " + " | ".join(missing[:3]) + (" ..." if len(missing) > 3 else ""))
    if absent_logs:
        problems.append("log lacks: " + " | ".join(absent_logs))
    if problems:
        r.verdict, r.why = "UNEXPECTED", "; ".join(problems)
    else:
        r.verdict = "known-fail"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tier", default="full", choices=("fast", "full", "slow", "all"),
                    help="fast: no cache, no world build; full: fast + the cache/tree/server tests "
                         "(default); slow: the long end-to-end ones only; all: everything")
    ap.add_argument("--only", nargs="*", default=[], help="run just these targets (any tier)")
    ap.add_argument("--expect", type=Path, default=DEFAULT_EXPECT)
    ap.add_argument("--obj-base", default="", help="PLATFORM_OBJ_BASE for every make")
    ap.add_argument("--make", default="", help="the make program (default $MAKE, else make / mingw32-make)")
    ap.add_argument("--make-arg", action="append", default=[], help="extra make argument (repeatable)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8, help="tests at once")
    ap.add_argument("--build-jobs", type=int, default=os.cpu_count() or 8, help="-j of the build step")
    ap.add_argument("--no-build", action="store_true", help="skip the check-maped-build step")
    ap.add_argument("--timeout", type=float, default=900, help="seconds per target")
    ap.add_argument("--port-base", type=int, default=int(os.environ.get("CHECK_MAPED_PORT_BASE", "0") or 0),
                    help="where to start looking for the blocks of 10 ports the targets marked 'ports' get "
                         "(default: below every platform's ephemeral range); every port of a block is "
                         "checked free by binding it")
    ap.add_argument("--logs", type=Path, default=None, help="log directory (default src/<objdir>/check_maped)")
    ap.add_argument("--platform", default=this_platform(), choices=PLATFORMS,
                    help="whose expectations to use (default: this machine's)")
    ap.add_argument("--print-expect", action="store_true",
                    help="print, for each target that did not pass, the expectation lines this run saw")
    args = ap.parse_args()

    targets = parse_expect(args.expect)
    if args.only:
        known = {t.name: t for t in targets}
        sel = [known.get(n) or Target(n, "full") for n in args.only]
    elif args.tier == "all":
        sel = targets
    elif args.tier == "full":
        sel = [t for t in targets if t.tier in ("fast", "full")]
    else:
        sel = [t for t in targets if t.tier == args.tier]
    sel = [t for t in sel if t.expect.get(args.platform, Expect()).kind != "absent"]

    make = make_command(args)
    objdir = ""
    try:
        # Without the .d reading and objverify: 11 s -> 1.5 s on Windows.
        q = subprocess.run(make + ["-s", "--no-print-directory", "CHECK_MAPED_PREBUILT=1", "OBJVERIFY_SKIP=1",
                                   "check-maped-print-objdir"], cwd=str(ROOT),
                           env=clean_env(), capture_output=True, text=True, timeout=120)
        objdir = q.stdout.strip().splitlines()[-1] if q.returncode == 0 and q.stdout.strip() else ""
    except (OSError, subprocess.TimeoutExpired, IndexError):
        objdir = ""
    logs = args.logs or (SRC / (objdir or "build") / "check_maped")
    # The last run's logs are kept beside this run's (<logs>.prev): a flake
    # seen once is gone if the next run wipes its log. An UNEXPECTED target's
    # log is also copied to <logs>_failures/<time>/, which nothing wipes.
    prev = logs.with_name(logs.name + ".prev")
    failures = logs.with_name(logs.name + "_failures") / time.strftime("%Y%m%d-%H%M%S")
    if logs.exists():
        shutil.rmtree(prev, ignore_errors=True)
        try:
            shutil.rmtree(logs / "tmp", ignore_errors=True)
            logs.rename(prev)
        except OSError:
            shutil.rmtree(logs, ignore_errors=True)
    (logs / "tmp").mkdir(parents=True, exist_ok=True)

    t0 = time.monotonic()
    build_s = 0.0
    # The full tier also needs the tree's server pack (test-torirsserver-revconfig).
    build_target = "check-maped-build" if all(t.tier == "fast" for t in sel) else "check-maped-build-full"
    if not args.no_build:
        print(f"check-maped: building what the tests share (make -j{args.build_jobs} {build_target}) ...",
              flush=True)
        rc, build_s = run_logged(make + [f"-j{args.build_jobs}", build_target], clean_env(),
                                 logs / "build.log", args.timeout * 2)
        print(f"check-maped: build rc={rc} in {build_s:.0f} s (log {logs / 'build.log'})", flush=True)
        if rc != 0:
            print(Path(logs / "build.log").read_text(errors="replace")[-3000:])
            print("check-maped: the shared build failed; nothing run")
            return 2

    print(f"check-maped: {len(sel)} targets ({args.tier if not args.only else 'selected'}), "
          f"{args.jobs} at once, platform {args.platform}, logs {logs}", flush=True)

    # Longest first: the wall time is the slowest test, so it should start at
    # once, not wait behind short ones for a free slot. The order is the last
    # run's seconds per target (kept beside the logs); unknown targets first.
    times_file = logs.parent / "check_maped_times.tsv"
    last: dict[str, float] = {}
    try:
        for line in times_file.read_text(encoding="utf-8").splitlines():
            name, _, secs = line.partition("\t")
            last[name] = float(secs)
    except (OSError, ValueError):
        pass
    sel.sort(key=lambda t: -last.get(t.name, 1e9))

    # Ports: most targets bind port 0 and say what they got (torirsmaped
    # --port-file, a session's ports.ini, tools/free_ports.py in the e2e
    # scripts). A target marked 'ports' still takes a block of 10 from here:
    # each block is checked free by binding every port of it, and by default
    # it lies below every platform's ephemeral range, where no port-0 bind or
    # outgoing connection lands (fixed blocks at 47100+ collided with those on
    # Linux, whose ephemeral range is 32768-60999).
    port_next = [args.port_base or FREE_PORTS_LOW + 10 * (os.getpid() % 500)]
    port_lock = threading.Lock()

    def port_block() -> int:
        with port_lock:
            base = port_next[0]
            while not all(bindable(p) for p in range(base, base + 10)):
                base += 10
                if base + 10 > 65535:
                    sys.exit("check-maped: no free block of 10 ports above --port-base")
            port_next[0] = base + 10
            return base

    def one(t: Target) -> Result:
        r = Result(t)
        tmp = logs / "tmp" / t.name
        tmp.mkdir(parents=True, exist_ok=True)
        env = clean_env()
        tmp_s = str(tmp.resolve()).replace("\\", "/")
        env.update({"TMPDIR": tmp_s, "TMP": tmp_s, "TEMP": tmp_s, "CHECK_MAPED_TMP": tmp_s})
        if t.ports:
            base = port_block()
            env["CHECK_MAPED_PORT_BASE"] = str(base)
        r.log = logs / f"t_{t.name}.log"
        # The build above read every .d and verified the objdir; the tests' own
        # makes need neither (src/makefile, CHECK_MAPED_PREBUILT).
        r.rc, r.seconds = run_logged(make + ["CHECK_MAPED_PREBUILT=1", "OBJVERIFY_SKIP=1"] + t.args + [t.name],
                                     env, r.log, t.timeout or args.timeout)
        text = r.log.read_text(errors="replace")
        r.checks, r.failed = read_counts(text)
        r.fails = read_fails(text, objdir)
        if r.rc != 0 and not r.failed:
            r.failed = max(1, len(r.fails))
        judge(r, t.expect.get(args.platform, Expect()), text)
        if r.verdict == "UNEXPECTED":
            try:
                failures.mkdir(parents=True, exist_ok=True)
                shutil.copy2(r.log, failures / r.log.name)
            except OSError as e:
                print(f"check-maped: could not keep {r.log}: {e}", flush=True)
        mark = "" if r.verdict in ("pass", "skip", "known-fail") else "  <-- " + r.why
        print(f"  {r.verdict:<11} {t.name:<40} {r.seconds:6.0f} s{mark}", flush=True)
        return r

    results: list[Result] = []
    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as pool:
            for r in pool.map(one, sel):
                results.append(r)
    except KeyboardInterrupt:
        with _running_lock:
            for p in list(_running):
                kill_tree(p)
        raise
    wall = time.monotonic() - t0

    # The table, slowest first, then the verdicts.
    lines = [f"{'target':<40} {'verdict':<11} {'rc':>3} {'checks':>7} {'failed':>6} {'secs':>6}"]
    for r in sorted(results, key=lambda r: -r.seconds):
        lines.append(f"{r.target.name:<40} {r.verdict:<11} {r.rc:>3} {r.checks:>7} {r.failed:>6} {r.seconds:>6.0f}"
                     + (f"  {r.why}" if r.why else ""))
    table = "\n".join(lines)
    with open(logs / "results.tsv", "w", encoding="utf-8") as f:
        f.write("target\tverdict\trc\tchecks\tfailed\tseconds\twhy\n")
        for r in results:
            f.write(f"{r.target.name}\t{r.verdict}\t{r.rc}\t{r.checks}\t{r.failed}\t{r.seconds:.0f}\t{r.why}\n")
        for r in results:
            for line in r.fails:
                f.write(f"#FAIL\t{r.target.name}\t{line}\n")
    last.update({r.target.name: r.seconds for r in results})
    try:
        times_file.write_text("".join(f"{n}\t{v:.0f}\n" for n, v in sorted(last.items())), encoding="utf-8")
    except OSError:
        pass
    bad = [r for r in results if r.verdict == "UNEXPECTED"]
    counts = {v: sum(1 for r in results if r.verdict == v) for v in ("pass", "known-fail", "skip", "UNEXPECTED")}
    print()
    print(table)
    print()
    print(f"check-maped: {len(results)} targets: {counts['pass']} pass, {counts['known-fail']} known-fail, "
          f"{counts['skip']} skip, {counts['UNEXPECTED']} UNEXPECTED; "
          f"{sum(r.checks for r in results)} checks; wall {wall:.0f} s (build {build_s:.0f} s); "
          f"logs {logs}")
    if bad:
        print(f"check-maped: the UNEXPECTED targets' logs are kept in {failures}")
    for r in bad:
        print(f"check-maped: UNEXPECTED {r.target.name}: {r.why} (log {r.log})")
        for line in r.fails[:5]:
            print(f"    FAIL {line}")
    if args.print_expect:
        print()
        for r in results:
            if r.verdict in ("pass",):
                continue
            print(f"{r.target.name} {r.target.tier}{' ports' if r.target.ports else ''}"
                  f"{f' timeout={r.target.timeout:.0f}' if r.target.timeout else ''}")
            if r.verdict == "skip" or (r.rc == 0 and "SKIPPED" in r.log.read_text(errors='replace')):
                print(f"  {args.platform} skip")
                continue
            for line in r.fails:
                print(f"  {args.platform} fail {line}")
            if not r.fails:
                tail = [l for l in r.log.read_text(errors="replace").splitlines()
                        if re.search(r"Assert|Segmentation|error:|Error \d|No such file", l)]
                print(f"  {args.platform} log {(tail[0].strip() if tail else '?')}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
