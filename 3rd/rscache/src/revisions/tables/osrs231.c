/*
 * Revision table: osrs231. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs231") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS231) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 231.
 *
 * Cache-side delta vs 230:
 *   - npc opcode 126 footprintSize (u16), with post-decode default
 *     footprintSize = (int)(0.4f * size * 128) when unset
 *   - clientscript PUSH_NULL (63) already took a 1-byte operand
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

const struct RSCache_Rev RSCACHE_REV_OSRS231 = {
    .name = "osrs231",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 231,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS231,
    .gfx = RSCACHE_GFX_SLOTS_OSRS231,
    .anim = RSCACHE_ANIM_SLOTS_OSRS231,
    .music = RSCACHE_MUSIC_SLOTS_OSRS231,
    .model = RSCACHE_MODEL_SLOTS_OSRS231,
    .seq = RSCACHE_SEQ_SLOTS_OSRS231,
    .obj = RSCACHE_OBJ_SLOTS_OSRS231,
    .npc = RSCACHE_NPC_SLOTS_OSRS231,
    .loc = RSCACHE_LOC_SLOTS_OSRS231,
    .misc = RSCACHE_MISC_SLOTS_OSRS231,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS231,
};
