#!/usr/bin/env python3
"""check-game-clock: no game logic reads the wall clock (docs/archive/2026-12/GAME_CLOCK.md).

Game time comes from the one game clock (src/clock/game_clock.{h,c}). A
PlatformWindow_Ticks64() call is allowed without comment in the clock itself,
the platform layer, the frame pacer (main/main_pacing.c), profiling (perf/),
telemetry (telemetry/) and tests. Anywhere else each call names why it is not
game time -- a pacing wait, a profiling span, a telemetry stamp, an IO or JS5
pump deadline, boot stats -- with a `wall-clock: <reason>` comment on its line
or on one of the two lines above it.

Usage: game_clock_audit.py <src dir>. Prints one line per unmarked read and
`total N` last; the gate passes on `total 0`.
"""
import os
import re
import sys

CALL = re.compile(r"\bPlatformWindow_Ticks64\s*\(")
MARK = "wall-clock:"
ALLOWED_DIRS = ("clock/", "platform/", "perf/", "telemetry/")
ALLOWED_FILES = ("main/main_pacing.c",)
SKIP_DIRS = ("build",)
EXTS = (".c", ".h", ".cpp", ".m", ".mm")


def allowed(rel):
    if rel.startswith(ALLOWED_DIRS) or rel in ALLOWED_FILES:
        return True
    return "/test/" in "/" + rel or rel.startswith("test/")


def strip_comment_only(line):
    s = line.strip()
    return s.startswith("*") or s.startswith("/*") or s.startswith("//")


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else "."
    total = 0
    for dirpath, dirnames, filenames in os.walk(root):
        rel_dir = os.path.relpath(dirpath, root)
        dirnames[:] = sorted(d for d in dirnames if not d.startswith(SKIP_DIRS))
        for name in sorted(filenames):
            if not name.endswith(EXTS):
                continue
            rel = os.path.normpath(os.path.join(rel_dir, name)).replace(os.sep, "/")
            if allowed(rel):
                continue
            try:
                with open(os.path.join(dirpath, name), encoding="utf-8", errors="replace") as f:
                    lines = f.readlines()
            except OSError:
                continue
            for i, line in enumerate(lines):
                if not CALL.search(line) or strip_comment_only(line):
                    continue
                window = lines[max(0, i - 2): i + 1]
                if any(MARK in w for w in window):
                    continue
                print("%s:%d: game logic reads the wall clock: %s" % (rel, i + 1, line.strip()))
                total += 1
    print("total %d" % total)
    return 0


if __name__ == "__main__":
    sys.exit(main())
