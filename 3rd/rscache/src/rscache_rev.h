#ifndef RSCACHE_REV_H
#define RSCACHE_REV_H

#include <stdint.h>

#include "rscache_profile.h"

// clang-format off
#include "forms/sound/sound_slots.h"
#include "forms/music/music_slots.h"
#include "forms/model/model_slots.h"
#include "forms/seq/seq_slots.h"
#include "forms/obj/obj_slots.h"
#include "forms/npc/npc_slots.h"
#include "forms/loc/loc_slots.h"
#include "forms/misc/misc_slots.h"
// clang-format on

/*
 * A revision, as data: its identity and, per datatype, the canonical form
 * (src/forms/<area>/<type>_vN.c) its bytes are laid out in.
 *
 * One `const struct RSCache_Rev RSCACHE_REV_<NAME>` per revision, in
 * src/revisions/tables/<name>.c, with every slot stated and no logic. The
 * registry (include/rscache_revs.h) lists them; `struct RSCache::rev` points at
 * the one a profile was made for.
 *
 * The slots are split by area so that each area's struct lives in a header its
 * own agent owns (src/forms/<area>/<area>_slots.h) and each area's per-revision
 * values in another (src/revisions/slots/slots_<area>.h). This file and the
 * tables never change when an area migrates.
 */
struct RSCache_Rev
{
    /** Canonical table name, e.g. "osrs239", "rs634_void". */
    const char* name;
    /** enum RSCache_Game. */
    int game;
    /** enum RSCache_Epoch. */
    int epoch;
    /** Game revision in `game`'s lineage. */
    int revision;
    /** RSCACHE_QUIRK_* the build carries. A quirk build is its own table
     *  (osrs184_kronos, rs634_void); forms never test quirks. */
    uint32_t quirks;

    struct RSCache_SoundSlots sound;
    struct RSCache_MusicSlots music;
    struct RSCache_ModelSlots model;
    struct RSCache_SeqSlots seq;
    struct RSCache_ObjSlots obj;
    struct RSCache_NpcSlots npc;
    struct RSCache_LocSlots loc;
    struct RSCache_MiscSlots misc;
};

#endif
