/*
 * Revision table: osrs235. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs235") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS235) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 235.
 *
 * Cache-side deltas vs 234:
 *   - npc opcodes 145 canHideForOverlap, 146 overlapTintHSL
 *   - loc opcode 95 soundVisibility (already under OSRS_220 gate)
 *   - container trailer revision may be 4 bytes when enough remain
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

const struct RSCache_Rev RSCACHE_REV_OSRS235 = {
    .name = "osrs235",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 235,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS235,
    .gfx = RSCACHE_GFX_SLOTS_OSRS235,
    .anim = RSCACHE_ANIM_SLOTS_OSRS235,
    .music = RSCACHE_MUSIC_SLOTS_OSRS235,
    .model = RSCACHE_MODEL_SLOTS_OSRS235,
    .seq = RSCACHE_SEQ_SLOTS_OSRS235,
    .obj = RSCACHE_OBJ_SLOTS_OSRS235,
    .npc = RSCACHE_NPC_SLOTS_OSRS235,
    .loc = RSCACHE_LOC_SLOTS_OSRS235,
    .misc = RSCACHE_MISC_SLOTS_OSRS235,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS235,
};
