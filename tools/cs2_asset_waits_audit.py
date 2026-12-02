#!/usr/bin/env python3
"""A client script never waits on an asset -- checked.

The owner's rule (2026-12-01): a CS2 client script never waits on an asset.
Scripts run on the main queue, and no frame is drawn until it is empty, so a
script parked on a load withholds frames and holds every packet and script
behind it. Ops that only SHOW something record it and continue (a continuation
fills it in); ops that return a value read data resident before any script
runs (the CS2 config store, src/cfgstore/cfgstore.h, built at boot; the
resident clientscript, interface and font-metric archives).

There is no allowlist any more (it emptied with the cs2-convert round). This
reads the source and fails when:

  1. a row of `k_task_cs2_yields` in src/game/task_cs2_run.c is marked
     REQUIRED (it waits). A VISUAL row is the documented fallback for a host
     without the app's continuation hook (a test, a tool) -- the op hands the
     asset to the hook and parks only where there is none, which the debug
     assert (task_cs2_assert_plan_may_wait) allows -- and a NONE row never
     parks;
  2. the retired allowlist `k_task_cs2_may_wait` comes back;
  3. a host op yields for a load (`rs_cs2_yield_load`, or the retired
     `rs_cs2_yield_if_group_missing`) from a function not in SITES below: the
     VISUAL ops' fallbacks only;
  4. Task_CS2Run queues a wait anywhere but the one yield path.

It prints the plans and every yield site, by function.

    tools/cs2_asset_waits_audit.py          (make -C src check-cs2-asset-waits)
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TASK = os.path.join(ROOT, "src", "game", "task_cs2_run.c")
HOSTS = [
    os.path.join(ROOT, "src", "game", name)
    for name in ("rs_cs2_host.c", "rs_cs2_client_ops.c", "rs_cs2_social_ops.c", "rs_cs2_market_ops.c")
]

# The host functions that may still yield for a load: the VISUAL ops, whose
# yield is reached only on a host without the app's continuation hook.
SITES = {
    "exec_worldmap": "worldmap (VISUAL: only a host without its hook)",
    "exec_widget_set_model": "model (VISUAL: only a host without its hook)",
    "exec_widget_set_model_kind": "model / loc_model / npc_head (VISUAL: only a host without its hook)",
    "exec_set_object": "setobject (VISUAL: only a host without its hooks)",
}

YIELD_CALL = re.compile(r"\b(rs_cs2_yield_load|rs_cs2_yield_if_group_missing)\s*\(")
FUNC_START = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*)\($")
ROW = re.compile(r"^\s*\[TASK_CS2_YIELD_([A-Z_]+)\]\s*=\s*\{\s*\"([a-z_]+)\",\s*TASK_CS2_WAIT_([A-Z]+)")


def read(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read().split("\n")


def block(lines, start_marker):
    """The lines of the initializer that starts at the line containing start_marker."""
    for i, line in enumerate(lines):
        if start_marker in line:
            out = []
            for j in range(i + 1, len(lines)):
                if lines[j].startswith("};"):
                    return out
                out.append(lines[j])
    return None


def main():
    failures = []
    task = read(TASK)

    rows = block(task, "k_task_cs2_yields[TASK_CS2_YIELD_COUNT] = {")
    if rows is None:
        print("check-cs2-asset-waits: cannot find k_task_cs2_yields in %s" % TASK)
        return 1
    if any("k_task_cs2_may_wait" in line for line in task):
        failures.append("k_task_cs2_may_wait (the retired allowlist) is back in task_cs2_run.c")
    plans = []
    for line in rows:
        m = ROW.match(line)
        if m:
            plans.append((m.group(1), m.group(2), m.group(3)))

    print("yield plans:")
    waiting = 0
    for enum, name, wait in plans:
        if wait == "NONE":
            if name not in ("none", "abort"):
                print("  %-11s %-9s never waits" % (name, wait))
            continue
        if wait == "VISUAL":
            print("  %-11s %-9s waits only on a host without its continuation hook" % (name, wait))
            continue
        waiting += 1
        print("  %-11s %-9s NOT ALLOWED: a client script must not wait" % (name, wait))
        failures.append("plan %s is %s" % (name, wait))
    print("  %d plans can make a client script wait" % waiting)

    queued = [i + 1 for i, line in enumerate(task) if "task_cs2_queue_wait(self," in line]
    if len(queued) != 1:
        failures.append("Task_CS2Run queues a wait in %d places (lines %s); only the yield path may"
                        % (len(queued), ", ".join(map(str, queued))))

    print("host ops that yield for a load:")
    total = 0
    for path in HOSTS:
        if not os.path.exists(path):
            continue
        func = None
        counts = {}
        for i, line in enumerate(read(path)):
            m = FUNC_START.match(line)
            if m:
                func = m.group(1)
                continue
            m = YIELD_CALL.search(line)
            if not m or func is None or func == m.group(1):
                continue
            if m.group(1) == "rs_cs2_yield_if_group_missing":
                failures.append("%s:%d: %s calls the retired group-missing yield" % (path, i + 1, func))
            counts.setdefault(func, []).append(i + 1)
        for func in sorted(counts):
            n = len(counts[func])
            total += n
            plan = SITES.get(func)
            print("  %-28s %2d  %s" % (func, n, plan if plan else "NOT ALLOWED"))
            if plan is None:
                failures.append("%s: %s yields for a load (lines %s) and is not a VISUAL op's fallback"
                                % (os.path.relpath(path, ROOT), func, ", ".join(map(str, counts[func]))))
    print("  %d call sites" % total)

    if failures:
        for f in failures:
            print("FAIL: " + f)
        print("check-cs2-asset-waits: FAIL")
        return 1
    print("check-cs2-asset-waits: PASS (no plan may make a client script wait; only VISUAL ops yield, on a host without their hook)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
