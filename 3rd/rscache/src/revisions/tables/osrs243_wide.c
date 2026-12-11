/*
 * Revision tables: osrs243 with wide ids (docs/PACK_REVCONFIG.md, "Wide ids
 * on the client"). Data only (make check-forms).
 *
 * osrs243's derived revisions, one per wide set and named for it as RSProt's
 * and the server's wires are (osrs243_<set>; loc 1, npc 2, obj 4): entry `m`
 * is RSCACHE_REV_OSRS243 with the slot of each type in `m` naming that type's
 * wide form. A derived revision is picked like any other, by name
 * (RSCache_ProfileByName, RSCache_RevByName), or from its base and set
 * (RSCache_RevDerived). Entry 0 is never handed out (the base is osrs243
 * itself); it is stated so the array has no hole. The identity is osrs243's,
 * so an identity finds the base and a derived profile passes
 * RSCache_ProfileRev.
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
#define RSCACHE_REV_OSRS243_WIDE_ENTRY(NAME, OBJ, NPC, LOC, MISC)                                         \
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
        .misc = MISC,                                                        \
        .cs2 = RSCACHE_CS2_SLOTS_OSRS243,                                                          \
    }

/* [mask]: bit 1 loc, 2 npc, 4 obj (RSCACHE_WIDE_*). */
const struct RSCache_Rev RSCACHE_REV_OSRS243_WIDE[8] = {
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243", RSCACHE_OBJ_SLOTS_OSRS243, RSCACHE_NPC_SLOTS_OSRS243,
                                   RSCACHE_LOC_SLOTS_OSRS243, RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_1", RSCACHE_OBJ_SLOTS_OSRS243,
                                   RSCACHE_NPC_SLOTS_OSRS243, RSCACHE_LOC_SLOTS_OSRS243_WIDE, RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_2", RSCACHE_OBJ_SLOTS_OSRS243,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243, RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_3", RSCACHE_OBJ_SLOTS_OSRS243,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243_WIDE, RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_4", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243, RSCACHE_LOC_SLOTS_OSRS243, RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_5", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243, RSCACHE_LOC_SLOTS_OSRS243_WIDE, RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_6", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243, RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_7", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243_WIDE, RSCACHE_MISC_SLOTS_OSRS243),
};

/* With `param` (RSCACHE_WIDE_PARAM, 8): 4-byte param keys in every type that
 * carries params. Stated for the sets a client can take, osrs243 and the full
 * loc npc obj set, since the server's bodies widen whichever of those its
 * pack states by param (docs/PACK_REVCONFIG.md). [0] is mask 8, [1] mask 15. */
const struct RSCache_Rev RSCACHE_REV_OSRS243_PARAM[2] = {
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_param", RSCACHE_OBJ_SLOTS_OSRS243_PARAM,
                                   RSCACHE_NPC_SLOTS_OSRS243_PARAM, RSCACHE_LOC_SLOTS_OSRS243_PARAM, RSCACHE_MISC_SLOTS_OSRS243_PARAM),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_loc_npc_obj_param", RSCACHE_OBJ_SLOTS_OSRS243_WIDE_PARAM,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE_PARAM,
                                   RSCACHE_LOC_SLOTS_OSRS243_WIDE_PARAM, RSCACHE_MISC_SLOTS_OSRS243_PARAM),
};
// clang-format on
