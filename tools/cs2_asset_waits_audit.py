#!/usr/bin/env python3
"""A client script never waits -- checked.

The owner's rule (2026-12-01): a CS2 client script never waits on an asset. A
script is a call (src/game/cs2_call.h): the VM has no answer that means "not
ready", so nothing it runs can park it. An op that only SHOWS something writes
the widget and hands the asset to the app's hook; an op that returns a value
reads data resident before any script runs.

What could bring a wait back is a second way in. This fails when:

  1. the CS2 VM or its host has a "not ready" answer again (EXECNO_YIELD, a
     THREAD_YIELDED status, a ThreadResume);
  2. a file on the script path makes a task or asks the assets table itself;
     the app's hooks do that, detached (the ComponentPack an op mounts inline
     is resident);
  3. host_exec is called anywhere but in CS2VM2_Ask.

    tools/cs2_asset_waits_audit.py          (make -C src check-cs2-asset-waits)
"""
import glob
import os
import re
import sys

SRC = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "src")
VM = sorted(glob.glob(os.path.join(SRC, "cs2vm2", "*.[ch]")) + glob.glob(os.path.join(SRC, "cs2vm2", "*.inc")))
PATH = [os.path.join(SRC, "game", name) for name in (
    "cs2_call.c", "cs2_call.h", "cs2_transmit.c", "cs2_transmit.h", "cs2_outbox.c", "cs2_outbox.h", "cs2_records.c", "cs2_records.h", "rs_cs2_dispatch.c", "rs_cs2_dispatch.h",
    "rs_cs2_host.c", "rs_cs2_host.h", "rs_cs2_client_ops.c", "rs_cs2_social_ops.c", "rs_cs2_market_ops.c")]

NOT_READY = re.compile(r"\bCS2VM_EXECNO_YIELD\b|\bCS2VM2_THREAD_YIELDED\b|\bCS2VM2_ThreadResume\b")
MAKES_TASK = re.compile(r"\bCreateTask_\w+\s*\(|\bTask_Spawn\w*\s*\(|\bAssets_(?:Await|Want)\w*\s*\(|\bPT_BEGIN\b")
HOST_EXEC = re.compile(r"->host_exec\s*\(")
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def code(path):
    """The file with every comment blanked, its line numbers kept."""
    with open(path, encoding="utf-8", errors="replace") as handle:
        return COMMENT.sub(lambda m: re.sub(r"[^\n]", " ", m.group()), handle.read())


def main():
    failures = []

    def report(path, text, match, what):
        line = text.count("\n", 0, match.start()) + 1
        failures.append("%s:%d: %s: %s" % (os.path.relpath(path, SRC), line, what, match.group().strip()))

    asks = 0
    for path in VM + PATH:
        text = code(path)
        for match in NOT_READY.finditer(text):
            report(path, text, match, "an answer that means 'not ready'")
        for match in HOST_EXEC.finditer(text):
            asks += 1
            if "CS2VM2_Ask(" not in text[max(0, match.start() - 300):match.start()]:
                report(path, text, match, "the host asked outside CS2VM2_Ask")
    for path in PATH:
        text = code(path)
        for match in MAKES_TASK.finditer(text):
            report(path, text, match, "a task or a load made on the script path")
    if asks != 1:
        failures.append("host_exec is called in %d places, not one" % asks)
    for line in failures:
        print("  " + line)
    if failures:
        print("check-cs2-asset-waits: FAIL")
        return 1
    print("check-cs2-asset-waits: PASS (%d files; the host is asked in one place)" % len(VM + PATH))
    return 0


if __name__ == "__main__":
    sys.exit(main())
