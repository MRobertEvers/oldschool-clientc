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

READ = re.compile(r"\b(ToriRS_IO_QueueCache\w*|RSCache_IO_\w+Load)\s*\(|\bDAT2_GROUP_AWAIT\s*\(")

RECORD = "a config record: 1-4 us to decode, less than a task costs, out of a group kept split on this thread"
GATHER = "many archives in one answer, at boot, for a table that stays"
TABLE = "a reference table: read once a session"
WORLD = "the world load's path (its gather, here and on the worker)"
INPUT = "its archives are the input of a sealed task, which should ask for them itself"
NEXT = "not converted yet"
# What the listed files read, and why it is not the store that reads it.
ROWS = {
    "coop/bridge/coop_fetch.c": "the store's reads",
    "engine/dat1/task_dat1_flotype_load.c": RECORD,
    "engine/dat1/task_dat1_font_load.c": NEXT,
    "engine/dat1/task_dat1_idk_load.c": RECORD,
    "engine/dat1/task_dat1_loc_load.c": RECORD,
    "engine/dat1/task_dat1_map_load.c": WORLD,
    "engine/dat1/task_dat1_npc_load.c": RECORD,
    "engine/dat1/task_dat1_obj_load.c": RECORD,
    "engine/dat1/task_dat1_preload.c": "the dat1 boot: whole tables, one read after another behind the loading bar",
    "engine/dat1/task_dat1_sequence_load.c": NEXT,
    "engine/dat1/task_dat1_sound_load.c": "the sound bank: one archive, kept for the session",
    "engine/dat1/task_dat1_spotanim_load.c": RECORD,
    "engine/dat1/task_dat1_sprite_load.c": NEXT,
    "engine/dat1/task_dat1_texture_load.c": NEXT,
    "engine/dat1/task_dat1_varbit_load.c": RECORD,
    "engine/dat2/task_dat2_cfgstore_gather.c": GATHER,
    "engine/dat2/task_dat2_resident_load.c": GATHER,
    "engine/dat2/task_dat2_preload.c": "boot: puts groups in the platform's own store and takes no bytes",
    "engine/dat2/task_dat2_config_warm.c": "boot: the config groups, split and kept on this thread",
    "engine/dat2/task_dat2_group_touch.c": RECORD,
    "engine/dat2/task_dat2_map_load.c": WORLD,
    "engine/dat2/task_dat2_ref_table_load.c": TABLE,
    "engine/dat2/task_dat2_clientscript_table_load.c": TABLE,
    "engine/dat2/task_dat2_model_facts.c": TABLE,
    "engine/dat2/task_dat2_sprite_load.c": TABLE,
    "engine/dat2/task_dat2_clientscript_load.c": NEXT,
    "engine/dat2/task_dat2_component_pack_load.c": NEXT,
    "engine/dat2/task_dat2_font_load.c": NEXT,
    "engine/dat2/task_dat2_music_load.c": INPUT,
    "engine/dat2/task_dat2_sound_load.c": INPUT,
    "engine/dat2/task_dat2_texture_load.c": NEXT,
    "engine/dat2/task_dat2_title_panel_load.c": NEXT,
    "engine/dat2/task_dat2_worldmap_geography_load.c": NEXT,
    "engine/dat2/task_dat2_worldmap_load.c": NEXT,
    "engine/dat2/task_dat2_sequence_load.c": RECORD,
    "engine/dat2/task_dat2_dbindex_load.c": RECORD,
    "engine/dat2/task_dat2_dbrow_load.c": RECORD,
    "engine/dat2/task_dat2_dbtable_load.c": RECORD,
    "engine/dat2/task_dat2_defaults_sprite_load.c": RECORD,
    "engine/dat2/task_dat2_enum_load.c": RECORD,
    "engine/dat2/task_dat2_flotype_load.c": RECORD,
    "engine/dat2/task_dat2_grouptype_load.c": RECORD,
    "engine/dat2/task_dat2_healthbar_load.c": RECORD,
    "engine/dat2/task_dat2_hitsplat_load.c": RECORD,
    "engine/dat2/task_dat2_idk_load.c": RECORD,
    "engine/dat2/task_dat2_invtype_load.c": RECORD,
    "engine/dat2/task_dat2_loc_load.c": RECORD,
    "engine/dat2/task_dat2_mapelement_load.c": RECORD,
    "engine/dat2/task_dat2_npc_load.c": RECORD,
    "engine/dat2/task_dat2_obj_load.c": RECORD,
    "engine/dat2/task_dat2_param_load.c": RECORD,
    "engine/dat2/task_dat2_soundscape_load.c": RECORD,
    "engine/dat2/task_dat2_spotanim_load.c": RECORD,
    "engine/dat2/task_dat2_struct_load.c": RECORD,
    "engine/dat2/task_dat2_underlay_load.c": RECORD,
    "engine/dat2/task_dat2_varbit_load.c": RECORD,
    "engine/dat2/task_dat2_varclantype_load.c": RECORD,
    "engine/dat2/task_dat2_varp_load.c": RECORD,
    "engine/dat2/task_dat2_wevconfig_load.c": RECORD,
}
# The declarations themselves.
DECLARE = {"asyncio.h", "cache/rscache_io.h", "engine/dat2/dat2_group_await.h"}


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
    waiting = sum(1 for path in ROWS if ROWS[path] == NEXT)
    print(f"{len(found)} file(s) read the cache, {waiting} of them {NEXT}; total {faults}")
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main())
