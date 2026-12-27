#!/usr/bin/env python3
"""Who reads the cache around the store (make -C src check-store-readers).

The store (src/coop/coop_store.h) is the one asker for the cache's bytes: a
sealed task names a key, and coop/bridge/coop_fetch.c reads it. A task that
still puts a cache read in its own IO item is a row below, with why. A file
that reads and has no row fails, and so does a row whose file no longer reads.

  store_readers.py <src>
"""
import os
import re
import sys

READ = re.compile(r"\b(ToriRS_IO_QueueCache\w*|RSCache_IO_\w+Load)\s*\(")

GATHER = "many archives in one answer, at boot, for a table that stays"
TABLE = "a reference table, read once a session, or a prefetch of what it lists"
WORLD = "the world load's path (its gather, here and on the worker)"
# What the listed files read, and why it is not the store that reads it.
ROWS = {
    "coop/bridge/coop_fetch.c": "the store's reads",
    "engine/dat1/task_dat1_map_load.c": WORLD,
    "engine/dat2/task_dat2_cfgstore_gather.c": GATHER,
    "engine/dat2/task_dat2_resident_load.c": GATHER,
    "engine/dat2/task_dat2_preload.c": "boot: puts groups in the platform's own store and takes no bytes",
    "engine/dat2/task_dat2_config_warm.c": "boot: config groups the executor may decompress on the worker thread, behind the loading bar",
    "engine/dat2/task_dat2_map_load.c": WORLD,
    "engine/dat2/task_dat2_ref_table_load.c": TABLE,
    "engine/dat2/task_dat2_varbit_load.c": TABLE,
    "engine/dat2/task_dat2_varp_load.c": TABLE,
    "engine/dat2/task_dat2_clientscript_table_load.c": TABLE,
    "engine/dat2/task_dat2_model_facts.c": TABLE,
    "engine/dat2/task_dat2_sprite_load.c": TABLE,
    "engine/dat2/task_dat2_component_pack_load.c": TABLE,
    "engine/dat2/task_dat2_title_panel_load.c": TABLE,
    "engine/dat2/task_dat2_worldmap_load.c": TABLE,
}
# The declarations themselves.
DECLARE = {"asyncio.h", "cache/rscache_io.h"}


def main():
    src = os.path.abspath(sys.argv[1])
    found = {}
    for folder, folders, files in os.walk(src):
        folders[:] = [name for name in folders if name != "test" and not name.startswith("build")]
        for name in files:
            path = os.path.relpath(os.path.join(folder, name), src).replace(os.sep, "/")
            if not name.endswith((".c", ".h", ".inc")) or name.endswith("_test.c") or path in DECLARE:
                continue
            lines = open(os.path.join(folder, name), encoding="latin-1").read().splitlines()
            reads = [number for number, line in enumerate(lines, 1) if READ.search(line) and not line.startswith(" *")]
            if reads:
                found[path] = reads
    faults = 0
    for path, lines in sorted(found.items()):
        if path not in ROWS:
            print(f"{path}:{lines[0]}: reads the cache around the store: ask for a key from a sealed task, or give it a row")
            faults += 1
    for path in sorted(set(ROWS) - set(found)):
        print(f"{path}: has a row and reads nothing")
        faults += 1
    print(f"{len(found)} file(s) read the cache around the store; total {faults}")
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
