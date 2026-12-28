#!/usr/bin/env python3
"""No include goes up (make -C src check-layers).

The client is a stack of layers, LAYERS below. A file may include its own layer
and any lower one. What a lower part has to tell a higher one it answers, or
leaves as an event to be read.

What went up on the day this was written is in tools/layers_today.txt, one
`file > included file` a line. The check fails on an include that goes up and is
not there, and on a line there whose include has gone: take the line out. So the
list only gets shorter. Do not add to it: move the code, or turn the call round.

A folder or a file of src/ that no layer names fails too: say where it belongs.

  check_layers.py [repository]           check
  check_layers.py [repository] --count   what goes up, by folder
  check_layers.py --self-test            break a small made-up tree, once for each rule; each must be caught

The servers, the editor's server and the tools are programs of their own and are
not judged (NOT_THE_CLIENT), nor are tests and benchmarks.
"""
import collections
import os
import re
import subprocess
import sys
import tempfile

# Highest first. A name with a dot is a file straight under src/.
LAYERS = [
    ("the loop", "main main.c"),
    ("the client put together", "app app.c app.h plugin plugin_chrome editor maped replay agent sideapp service bootmanifest "
                                "boot_telemetry.c boot_telemetry.h executor_config.c executor_config.h"),
    ("the game", "game"),
    ("pictures", "render"),
    ("cache files to usable things", "engine library task/kinds task/workers"),
    ("the operating system", "platform"),
    ("the interface tree", "ui"),
    ("parts that know none of the others", "world worldstream painters zonelight cs2vm2 cs1vm input audio net js5 cfgstore "
                                           "revconfig cache"),
    ("what everything stands on", "mem log telemetry perf clock cmd io features modelfacts task ledger varp varc inv "
                                  "asyncio.h asyncio_abi.c pacer.c pacer.h task_order.h task_profiling.h task_runner.h "
                                  "task_runner_profiling.h task_runner_telemetry.h task_trigger.c task_trigger.h torirs_env.h "
                                  "torirs_env_values.c torirs_env_values.h torirs_viewport_letterbox.h"),
]
NOT_THE_CLIENT = set("torirsserver torirsmaped torirspack ioserver websiteserver accountserver hiscoresserver daemon devstore "
                     "scriptrun serverscript content web test".split())
# (A folder in a folder may have a layer of its own: task/kinds.)
# The renderer is told which zone to bake, send or free by one file, so that the world stream's order is the only one.
ZONE_WORK = (re.compile(r"\btrspk_host_\w+\s*\("), "src/app/app_world_stream.c")
LIST = "tools/layers_today.txt"

LEVEL = {name: len(LAYERS) - i for i, (_, names) in enumerate(LAYERS) for name in names.split()}
SOURCE = (".c", ".h", ".m", ".mm", ".cpp", ".inc")


def layer_name(path):
    """What LAYERS calls the place `path` is in."""
    parts = path.split("/")
    return "/".join(parts[1:3]) if "/".join(parts[1:3]) in LEVEL else parts[1]


def judged(path):
    parts = path.split("/")
    return parts[0] == "src" and parts[1] not in NOT_THE_CLIENT and "test" not in parts and "bench" not in parts


def self_test():
    good = {"src/ui/a.c": '#include "world/w.h"\n', "src/world/w.h": "", "src/game/g.h": "", "src/world/w.c": '#include "game/g.h"\n',
            "src/app/app_world_stream.c": "trspk_host_bake();\n", LIST: "src/world/w.c > src/game/g.h\n"}
    broken = {
        "nothing": ({}, None),
        "an include that goes up": ({"src/ui/a.c": '#include "game/g.h"\n'}, "src/ui/a.c: includes src/game/g.h"),
        "the same from beside it": ({"src/ui/a.c": '#include "../game/g.h"\n'}, "src/ui/a.c: includes src/game/g.h"),
        "a listed include that has gone": ({"src/world/w.c": ""}, "take the line out"),
        "up into a folder with a layer of its own": ({"src/task/t.c": '#include "task/kinds/k.h"\n', "src/task/kinds/k.h": ""},
                                                     "src/task/t.c: includes src/task/kinds/k.h"),
        "a folder no layer names": ({"src/new/n.c": ""}, "no layer names new"),
        "zone work from elsewhere": ({"src/app/x.c": "trspk_host_bake();\n"}, "src/app/x.c: gives the renderer zone work"),
        "zone work in a comment": ({"src/app/x.c": "/* trspk_host_bake() */\n"}, None),
    }
    wrong = 0
    for what, (change, expected) in broken.items():
        with tempfile.TemporaryDirectory() as root:
            for path, text in {**good, **change}.items():
                os.makedirs(os.path.join(root, os.path.dirname(path)), exist_ok=True)
                open(os.path.join(root, path), "w", encoding="utf-8").write(text)
            subprocess.check_call(["git", "init", "-q", root])
            r = subprocess.run([sys.executable, os.path.abspath(__file__), root], capture_output=True, text=True)
        if r.returncode != (1 if expected else 0) or (expected or "") not in r.stdout:
            wrong += 1
            print("self-test: %s: exit %d\n%s%s" % (what, r.returncode, r.stdout, r.stderr))
    print("self-test: %d of %d cases as they should be" % (len(broken) - wrong, len(broken)))
    return 1 if wrong else 0


def main():
    if "--self-test" in sys.argv:
        return self_test()
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    root = args[0] if args else "."
    # New files count before they are committed.
    listed = subprocess.check_output(
        ["git", "-C", root, "ls-files", "--cached", "--others", "--exclude-standard", "src", "3rd"], text=True)
    files = sorted({f for f in listed.splitlines() if f.endswith(SOURCE) and os.path.isfile(os.path.join(root, f))})
    known = set(files)
    by_name = collections.defaultdict(list)
    for f in files:
        by_name[os.path.basename(f)].append(f)

    def resolve(of, name):
        for c in (os.path.normpath(os.path.join(os.path.dirname(of), name)), "src/" + name):
            if c in known:
                return c
        # Through an -I of the makefile: the shortest path that ends so.
        return min((f for f in by_name[os.path.basename(name)] if f.endswith("/" + name)), key=len, default=None)

    bad, up, seen = [], set(), 0
    for f in files:
        if not judged(f):
            continue
        name = layer_name(f)
        if name not in LEVEL:
            bad.append("%s: no layer names %s (LAYERS in tools/check_layers.py)" % (f, name))
            continue
        text = open(os.path.join(root, f), encoding="utf-8", errors="replace").read()
        for inc in re.findall(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', text, re.M):
            to = resolve(f, inc)
            if not to or not judged(to) or layer_name(to) not in LEVEL:
                continue
            seen += 1
            if LEVEL[layer_name(to)] > LEVEL[name]:
                up.add((f, to))
        if f != ZONE_WORK[1] and "trspk_host_" in text:
            code = re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)
            if ZONE_WORK[0].search(code):
                bad.append("%s: gives the renderer zone work; only %s does" % (f, ZONE_WORK[1]))

    if "--count" in sys.argv:
        of = layer_name
        for (a, b), n in collections.Counter((of(a), of(b)) for a, b in up).most_common():
            print("%4d  %s -> %s" % (n, a, b))
        print("%4d  of %d includes, from %d files" % (len(up), seen, len({a for a, _ in up})))
        return 0

    today = set()
    for line in open(os.path.join(root, LIST), encoding="utf-8"):
        line = line.split("#")[0].strip()
        if line:
            today.add(tuple(p.strip() for p in line.split(">")))
    bad += ["%s: includes %s, which is higher up (%s)" % (a, b, LAYERS[len(LAYERS) - LEVEL[layer_name(b)]][0])
            for a, b in sorted(up - today)]
    bad += ["%s: no include of %s goes up any more; take the line out of %s" % (a, b, LIST) for a, b in sorted(today - up)]
    for b in bad:
        print(b)
    print("%d includes, %d go up and are listed, %d wrong" % (seen, len(up & today), len(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
