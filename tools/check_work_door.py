#!/usr/bin/env python3
"""Work is started through app/work/app_work.h (make -C src check-work-door).

The client starts work with one of App_WorkBeforePicture, App_WorkWhenHere,
App_WorkLater and App_WorkLaterSave, and a load with CacheProvider_StartLoad. A
task starts another with Task_Spawn. What those are made of, the calls that put a
task on a queue by name (DOORS), is for the files of HOME and for the few in
TODAY, each with how many it has. The check fails on one more, and on one fewer:
then lower the number. Do not add to it.

  check_work_door.py [repository]
  check_work_door.py --self-test   break a small made-up tree; each must be caught
"""
import os
import re
import subprocess
import sys
import tempfile

DOORS = re.compile(r"\b(ToriRS_TaskQueue_Add|ToriRS_TaskQueue_AddParallelPoolSubTask|TaskRunner_Post|Task_SpawnOn)\s*\(")
HOME = ("src/task/asyncio.h", "src/task/task_runner.h", "src/app/work/")
TODAY = {
    # CacheProvider_StartLoad itself.
    "src/engine/cache_provider.h": 1,
    # RS_Continuation_Start itself: onto the landing queue.
    "src/game/rs_continuation.h": 1,
    # The worker thread's side, and the link to it: they have queues of their own.
    "src/task/workers/task_workers.c": 1,
    "src/library/cache_library.c": 3,
    "src/library/cache_library_client.c": 1,
}
NOT_THE_CLIENT = ("src/torirsserver/", "src/torirsmaped/", "src/torirspack/")


def check(root):
    listed = subprocess.check_output(
        ["git", "-C", root, "ls-files", "--cached", "--others", "--exclude-standard", "src"], text=True).splitlines()
    found, bad = {}, []
    for f in sorted(set(listed)):
        if not f.endswith((".c", ".h")) or f.startswith(HOME + NOT_THE_CLIENT) or "/test/" in f:
            continue
        path = os.path.join(root, f)
        if not os.path.isfile(path):
            continue
        text = open(path, encoding="utf-8", errors="replace").read()
        text = re.sub(r"/\*.*?\*/|//[^\n]*", lambda m: "\n" * m[0].count("\n"), text, flags=re.S)
        lines = [(text[:m.start()].count("\n") + 1, m[1]) for m in DOORS.finditer(text)]
        if lines:
            found[f] = lines
    for f, lines in found.items():
        if len(lines) > TODAY.get(f, 0):
            bad += ["%s:%d: %s puts a task on a queue by name; start it through app/work/app_work.h" % (f, n, name)
                    for n, name in lines]
    for f, n in TODAY.items():
        if len(found.get(f, [])) < n:
            bad.append("%s: %d such calls, not %d any more; lower it in tools/check_work_door.py"
                       % (f, len(found.get(f, [])), n))
    return bad


def self_test():
    good = {f: "    ToriRS_TaskQueue_Add(q, t);\n" * n for f, n in TODAY.items()}
    good["src/app/work/x.c"] = good["src/app/test/x.c"] = "    TaskRunner_Post(r, t);\n"
    cases = {
        "nothing": ({}, None),
        "a post from the game": ({"src/game/g.c": "    TaskRunner_Post(&app->main_queue, t);\n"}, "src/game/g.c:1"),
        "one in a comment": ({"src/game/g.c": "/* TaskRunner_Post(r, t) */\n"}, None),
        "one more where one is": ({"src/task/workers/task_workers.c": "ToriRS_TaskQueue_Add(q, t);\n" * 2}, "task_workers.c:2"),
        "one that has gone": ({"src/task/workers/task_workers.c": ""}, "lower it"),
    }
    wrong = 0
    for what, (change, expected) in cases.items():
        with tempfile.TemporaryDirectory() as root:
            for path, text in {**good, **change}.items():
                os.makedirs(os.path.join(root, os.path.dirname(path)), exist_ok=True)
                open(os.path.join(root, path), "w", encoding="utf-8").write(text)
            subprocess.check_call(["git", "init", "-q", root])
            bad = check(root)
        if bool(bad) != bool(expected) or (expected or "") not in "\n".join(bad):
            wrong += 1
            print("self-test: %s: %s" % (what, bad))
    print("self-test: %d of %d cases as they should be" % (len(cases) - wrong, len(cases)))
    return 1 if wrong else 0


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        sys.exit(self_test())
    problems = check(sys.argv[1] if len(sys.argv) > 1 else ".")
    print("\n".join(problems + ["%d wrong" % len(problems)]))
    sys.exit(1 if problems else 0)
