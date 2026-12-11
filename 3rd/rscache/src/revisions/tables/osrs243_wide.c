/*
 * Revision tables: osrs243 with wide ids (docs/PACK_REVCONFIG.md, "Wide ids
 * on the client"). Data only (make check-forms).
 *
 * One table per wide set, indexed by the RSCACHE_WIDE_* mask: entry `m` is
 * RSCACHE_REV_OSRS243 with the slot of each type in `m` naming that type's
 * wide form. Entry 0 is never handed out (RSCache_ProfileWiden keeps the
 * plain table for an empty set); it is stated so the array has no hole. The
 * identity is osrs243's, so a widened profile passes RSCache_ProfileRev.
 * Not in the registry: no name or identity finds these, only
 * RSCache_ProfileWiden.
 */

#include "../../rscache_rev.h"
#include "../slots/slots_sound.h"
#include "../slots/slots_gfx.h"
#include "../slots/slots_anim.h"
#include "../slots/slots_music.h"
#include "../slots/slots_model.h"
#include "../slots/slots_seq.h"
#include "../slots/slots_obj.h"
#include "../slots/slots_npc.h"
#include "../slots/slots_loc.h"
#include "../slots/slots_misc.h"
#include "../slots/slots_cs2.h"

// clang-format off
#define RSCACHE_REV_OSRS243_WIDE_ENTRY(NAME, OBJ, NPC, LOC)                                         \
    {                                                                                              \
        .name = NAME,                                                                              \
        .game = RSCACHE_GAME_OLDSCHOOL,                                                            \
        .epoch = RSCACHE_EPOCH_DAT2,                                                               \
        .revision = 243,                                                                           \
        .quirks = RSCACHE_QUIRK_NONE,                                                              \
        .sound = RSCACHE_SOUND_SLOTS_OSRS243,                                                      \
        .gfx = RSCACHE_GFX_SLOTS_OSRS243,                                                          \
        .anim = RSCACHE_ANIM_SLOTS_OSRS243,                                                        \
        .music = RSCACHE_MUSIC_SLOTS_OSRS243,                                                      \
        .model = RSCACHE_MODEL_SLOTS_OSRS243,                                                      \
        .seq = RSCACHE_SEQ_SLOTS_OSRS243,                                                          \
        .obj = OBJ,                                                                                \
        .npc = NPC,                                                                                \
        .loc = LOC,                                                                                \
        .misc = RSCACHE_MISC_SLOTS_OSRS243,                                                        \
        .cs2 = RSCACHE_CS2_SLOTS_OSRS243,                                                          \
    }

/* [mask]: bit 1 loc, 2 npc, 4 obj (RSCACHE_WIDE_*). */
const struct RSCache_Rev RSCACHE_REV_OSRS243_WIDE[8] = {
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243", RSCACHE_OBJ_SLOTS_OSRS243, RSCACHE_NPC_SLOTS_OSRS243,
                                   RSCACHE_LOC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243+wide=loc", RSCACHE_OBJ_SLOTS_OSRS243,
                                   RSCACHE_NPC_SLOTS_OSRS243, RSCACHE_LOC_SLOTS_OSRS243_WIDE),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243+wide=npc", RSCACHE_OBJ_SLOTS_OSRS243,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243+wide=loc,npc", RSCACHE_OBJ_SLOTS_OSRS243,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243_WIDE),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243+wide=obj", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243, RSCACHE_LOC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243+wide=loc,obj", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243, RSCACHE_LOC_SLOTS_OSRS243_WIDE),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243+wide=npc,obj", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243+wide=loc,npc,obj", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243_WIDE),
};
// clang-format on
