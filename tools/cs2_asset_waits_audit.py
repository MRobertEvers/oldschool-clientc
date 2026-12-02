#!/usr/bin/env python3
"""A client script never waits on an asset -- what may still wait, checked.

The owner's rule (2026-12-01): a CS2 client script never waits on an asset.
Scripts run on the main queue, and no frame is drawn until it is empty, so a
script parked on a load withholds frames and holds every packet and script
behind it. Ops that only SHOW something record it and continue (a continuation
fills it in); ops that return a value read data resident before any script runs.

While the value-returning kinds are converted one at a time, some yield plans
may still park a script. They are listed in src/game/task_cs2_run.c,
`k_task_cs2_may_wait` -- the list a debug build's assert reads
(task_cs2_assert_may_wait) -- and that list only shrinks. This reads the source
and fails when:

  1. a row of `k_task_cs2_yields` is marked REQUIRED (it waits) and its plan
     is not on `k_task_cs2_may_wait`. A VISUAL row is converted -- its op hands
     the asset to the app's continuation hook and parks only on a host with no
     such hook (a test, a tool), which the debug assert allows -- unless it is
     on the list (setobject, which also waits for its objtype's pose);
  2. a host op yields for a load (`rs_cs2_yield_load` / `db_yield_load`, or the
     retired `rs_cs2_yield_if_group_missing`) from a function not in SITES
     below, i.e. one that serves no plan on the list;
  3. Task_CS2Run queues a wait anywhere but the one yield path (a second
     `task_cs2_queue_wait`, as the task's own entry script once had).

It prints the plans that can still wait and every yield site, by function.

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

# The host functions that may still yield for a load, and the plan each one's
# yield is planned as. Only shrinks, with k_task_cs2_may_wait: a function goes
# when its op stops waiting.
SITES = {
    "exec_inv_size": "invtype",
    "exec_para_height": "font",
    "exec_enum_lookup": "enum",
    "exec_enum_output_count": "enum",
    "exec_enum_get_inputs": "enum",
    "exec_worldmap": "worldmap (converted: only a host without its hook)",
    "exec_mec": "mapelement",
    "exec_struct_param": "struct",
    "exec_cc_getcomponentparam": "struct",
    "exec_if_query_refine": "struct",
    "exec_cc_find_param": "params",
    "exec_oc_param": "obj",
    "exec_oc_int_param": "obj",
    "exec_oc_name": "obj",
    "exec_oc_placeholder_pair": "obj",
    "exec_oc_op": "obj",
    "exec_oc_examine": "obj",
    "exec_stockmarket_obj_flag": "obj",
    "exec_oc_shiftclickiop": "obj",
    "exec_oc_byid": "objall",
    "exec_oc_find": "objall",
    "exec_nc_name": "npc",
    "exec_type_param": "npc_param / loc_param",
    "exec_set_object": "setobject",
    # Converted (VISUAL): these yield only on a host without the app's hook.
    "exec_widget_set_model": "model (converted: only a host without its hook)",
    "exec_widget_set_model_kind": "model / loc_model / npc_head (converted: only a host without its hook)",
    "db_row_or_yield": "dbrow",
    "db_index_or_yield": "dbindex",
    "db_table_or_yield": "dbtable",
    "db_yield_load": "dbrow / dbindex / dbtable",
}

YIELD_CALL = re.compile(r"\b(rs_cs2_yield_load|db_yield_load|rs_cs2_yield_if_group_missing)\s*\(")
FUNC_START = re.compile(r"^([A-Za-z_][A-Za-z0-9_]*)\($")
ROW = re.compile(r"^\s*\[TASK_CS2_YIELD_([A-Z_]+)\]\s*=\s*\{\s*\"([a-z_]+)\",\s*TASK_CS2_WAIT_([A-Z]+)")
MAY = re.compile(r"^\s*\[TASK_CS2_YIELD_([A-Z_]+)\]\s*=\s*true,")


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
    may_lines = block(task, "k_task_cs2_may_wait[TASK_CS2_YIELD_COUNT] = {")
    if rows is None or may_lines is None:
        print("check-cs2-asset-waits: cannot find k_task_cs2_yields / k_task_cs2_may_wait in %s" % TASK)
        return 1
    plans = []
    for line in rows:
        m = ROW.match(line)
        if m:
            plans.append((m.group(1), m.group(2), m.group(3)))
    may = set()
    for line in may_lines:
        m = MAY.match(line)
        if m:
            may.add(m.group(1))

    print("yield plans, against k_task_cs2_may_wait:")
    waiting = 0
    for enum, name, wait in plans:
        if wait == "NONE":
            if name not in ("none", "abort"):
                print("  %-11s %-9s converted: never waits" % (name, wait))
            continue
        if wait == "VISUAL" and enum not in may:
            print("  %-11s %-9s converted: waits only on a host without its continuation hook" % (name, wait))
            continue
        waiting += 1
        ok = enum in may
        print("  %-11s %-9s %s" % (name, wait, "still allowed to wait" if ok else "NOT ALLOWED"))
        if not ok:
            failures.append("plan %s is %s but not on k_task_cs2_may_wait" % (name, wait))
    for enum in sorted(may):
        if not any(e == enum and w in ("REQUIRED", "VISUAL") for e, _, w in plans):
            print("  (allowlist names %s, which cannot wait any more: take it off)" % enum)
            failures.append("k_task_cs2_may_wait names %s, which no longer waits" % enum)
    print("  %d plans can still make a client script wait; %d on the allowlist" % (waiting, len(may)))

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
                failures.append("%s: %s yields for a load (lines %s) and serves no plan on the allowlist"
                                % (os.path.relpath(path, ROOT), func, ", ".join(map(str, counts[func]))))
    print("  %d call sites" % total)

    if failures:
        for f in failures:
            print("FAIL: " + f)
        print("check-cs2-asset-waits: FAIL")
        return 1
    print("check-cs2-asset-waits: PASS (only allowlisted plans and ops can make a script wait)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
