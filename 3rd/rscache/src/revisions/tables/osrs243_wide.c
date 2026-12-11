/*
 * Revision tables: osrs243 with wide ids (docs/PACK_REVCONFIG.md, "Wide ids
 * on the client"). Data only (make check-forms).
 *
 * osrs243's derived revisions, one per wide set and named for it as RSProt's
 * and the server's wires are: osrs243_<set>, the set's types joined with '_' in
 * RSCACHE_WIDE_* bit order (osrs243_loc_npc_obj). Each is RSCACHE_REV_OSRS243
 * with the slot of each type in its set naming that type's wide form. A
 * derived revision is picked like any other, by name (RSCache_ProfileByName,
 * RSCache_RevByName), or from its base and set (RSCache_RevDerived); a set
 * with no entry here has no revision. The identity is osrs243's,
 * so an identity finds the base and a derived profile passes
 * RSCache_ProfileRev.
 */

#include "../../rscache_rev.h"
#include "../../rscache_profile.h"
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

/*
 * The derived revisions, by set: the sets a pack revconfig can name (each with
 * an rsprot table, spec/tables/osrs243_<set>.ini, and a server wire), and
 * those widened by `param` for the server's bodies. RSCACHE_REV_OSRS243_DERIVED_MASK
 * is each entry's set (RSCACHE_WIDE_*), in the same order.
 */
const struct RSCache_Rev RSCACHE_REV_OSRS243_DERIVED[RSCACHE_REV_OSRS243_DERIVED_COUNT] = {
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_loc_npc_obj", RSCACHE_OBJ_SLOTS_OSRS243_WIDE,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE, RSCACHE_LOC_SLOTS_OSRS243_WIDE,
                                   RSCACHE_MISC_SLOTS_OSRS243),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_param", RSCACHE_OBJ_SLOTS_OSRS243_PARAM,
                                   RSCACHE_NPC_SLOTS_OSRS243_PARAM, RSCACHE_LOC_SLOTS_OSRS243_PARAM,
                                   RSCACHE_MISC_SLOTS_OSRS243_PARAM),
    RSCACHE_REV_OSRS243_WIDE_ENTRY("osrs243_loc_npc_obj_param", RSCACHE_OBJ_SLOTS_OSRS243_WIDE_PARAM,
                                   RSCACHE_NPC_SLOTS_OSRS243_WIDE_PARAM,
                                   RSCACHE_LOC_SLOTS_OSRS243_WIDE_PARAM,
                                   RSCACHE_MISC_SLOTS_OSRS243_PARAM),
};

const uint32_t RSCACHE_REV_OSRS243_DERIVED_MASK[RSCACHE_REV_OSRS243_DERIVED_COUNT] = {
    RSCACHE_WIDE_LOC | RSCACHE_WIDE_NPC | RSCACHE_WIDE_OBJ,
    RSCACHE_WIDE_PARAM,
    RSCACHE_WIDE_LOC | RSCACHE_WIDE_NPC | RSCACHE_WIDE_OBJ | RSCACHE_WIDE_PARAM,
};

/* 1 where a client can take the set: RSProt has its table
 * (3rd/rsprot/spec/tables/<name>.ini), so the client a codec and the server a
 * wire. 0: the server's bodies only. test-wide-ids-wire holds this to the wires
 * and codecs that exist. */
const uint8_t RSCACHE_REV_OSRS243_DERIVED_CLIENT[RSCACHE_REV_OSRS243_DERIVED_COUNT] = {
    1,
    0,
    0,
};
// clang-format on
