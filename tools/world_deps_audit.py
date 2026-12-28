#!/usr/bin/env python3
"""The world module's boundary: what src/world may include, and that World takes
no callbacks.

src/world is simulation state. It names scene elements, sequences, locs and
npcs by id; it does not reach the renderer, the painter, the cache, the world
builder or the App. Its outputs are events and journals, its inputs data the
App hands it before a cycle (docs: the World Module Boundaries plan).

Three checks, every file under src/world (tests excluded):

  1. no #include of a header outside the module's allowed set;
  2. no function-pointer field in `struct World`, and no World_Set*Fn setter;
  3. no function-pointer type or parameter in any of its headers: nothing
     outside the module hands it code to call back (CALLBACK_OK names the
     module-internal exceptions).

`make -C src check-world-deps` also links the module alone
(test-world-module): a call out of it fails there even when no header says so.

A KNOWN entry is a violation the plan has not removed yet: it is listed, not
counted. Remove its line when the step that ends it lands. Run from src/makefile
as check-world-deps; the last line must read `total 0`.
"""
import os
import re
import sys

root = sys.argv[1] if len(sys.argv) > 1 else "src"
world = os.path.join(root, "world")

# Prefixes of what the module may include (beyond the C library and itself).
ALLOWED = (
    "world/", "mem/", "log/", "features/", "torirs_env.h",
    # the module's own headers, included by bare name from inside it
    "entity_", "world", "wev", "worldview.h", "proj_spawn_latch.h",
    # 3rd/toridraw's value helpers: fixed-point trig and the byte wire
    # (toridraw_wire_sections.h: a stream read in units; libc alone)
    "toridraw_math.h", "toridraw_wire.h", "toridraw_wire_sections.h",
)
FORBIDDEN_HINT = ("painters/", "engine/", "render/", "app/", "app.h", "toridraw_scene", "toridraw_model",
                  "toridraw_element_id", "toridraw_alloc", "cache", "rscache")

# Violations a plan has yet to remove: (file, text) -> the step that ends it.
# Empty since the World Module Boundaries plan landed; a new entry needs one.
KNOWN = {
}

# Function pointers in src/world headers that are not a way back out of the
# module: (header, name) -> why.
CALLBACK_OK = {
    ("world/map/action_plan.h", "lt"): "lua_sort's comparator: the module's own sort, its callers are its own",
}

hits = []
known = []


def report(key, where):
    if key in KNOWN:
        known.append("%s  (known: %s)" % (where, KNOWN[key]))
    else:
        hits.append(where)


for d, dirs, files in os.walk(world):
    if os.path.basename(d) == "test":
        dirs[:] = []
        continue
    for f in sorted(files):
        if not f.endswith((".c", ".h")):
            continue
        p = os.path.join(d, f)
        rel = os.path.relpath(p, root)
        text = open(p, encoding="utf-8", errors="replace").read()
        for n, line in enumerate(text.split("\n"), 1):
            m = re.match(r'\s*#\s*include\s*"([^"]+)"', line)
            if not m:
                continue
            inc = m.group(1)
            if inc.startswith(ALLOWED) or os.path.exists(os.path.join(d, inc)):
                continue
            report((rel, inc), "%s:%d: includes \"%s\"" % (rel, n, inc))

# struct World: function pointers, and fields whose type is a vtable of them
wh = open(os.path.join(world, "world.h"), encoding="utf-8").read()
m = re.search(r"\nstruct World\n\{(.*?)\n\};", wh, re.S)
assert m, "struct World not found in world.h"
body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
body = re.sub(r"//[^\n]*", "", body)
for line in body.split("\n"):
    fp = re.search(r"\(\s*\*\s*(\w+)\s*\)\s*\(", line)
    if fp:
        report(("struct World", fp.group(1)), "world/world.h: struct World field %s is a function pointer" % fp.group(1))
        continue
    fn = re.match(r"\s*(World_\w+Fn)\s+(\w+)\s*;", line)
    if fn:
        report(("struct World", fn.group(2)), "world/world.h: struct World field %s is a %s" % (fn.group(2), fn.group(1)))
        continue
    src = re.match(r"\s*struct\s+World_SeqSource\s+(\w+)\s*;", line)
    if src:
        report(("struct World", src.group(1)), "world/world.h: struct World field %s is a getter vtable" % src.group(1))

# 3. function-pointer types and parameters in the module's headers
for d, dirs, files in os.walk(world):
    if os.path.basename(d) == "test":
        dirs[:] = []
        continue
    for f in sorted(files):
        if not f.endswith(".h"):
            continue
        p = os.path.join(d, f)
        rel = os.path.relpath(p, root)
        text = open(p, encoding="utf-8", errors="replace").read()
        text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
        text = re.sub(r"//[^\n]*", "", text)
        for n, line in enumerate(text.split("\n"), 1):
            for fp in re.finditer(r"\(\s*\*\s*(\w+)\s*\)\s*\(", line):
                if (rel, fp.group(1)) in CALLBACK_OK:
                    continue
                report((rel, fp.group(1)), "%s:%d: function pointer %s" % (rel, n, fp.group(1)))

for k in known:
    print(k)
for h in hits:
    print(h)
print("total", len(hits))
