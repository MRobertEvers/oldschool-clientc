/*
 * Revision table: osrs236. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs236") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS236) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 236.
 *
 * Cache-side deltas vs 235:
 *   - npc opcodes 130 idleAnimRestart, 147 zbuf=false
 *   - loc opcode 96 raise (already under OSRS_220 gate)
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

const struct RSCache_Rev RSCACHE_REV_OSRS236 = {
    .name = "osrs236",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 236,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS236,
    .gfx = RSCACHE_GFX_SLOTS_OSRS236,
    .anim = RSCACHE_ANIM_SLOTS_OSRS236,
    .music = RSCACHE_MUSIC_SLOTS_OSRS236,
    .model = RSCACHE_MODEL_SLOTS_OSRS236,
    .seq = RSCACHE_SEQ_SLOTS_OSRS236,
    .obj = RSCACHE_OBJ_SLOTS_OSRS236,
    .npc = RSCACHE_NPC_SLOTS_OSRS236,
    .loc = RSCACHE_LOC_SLOTS_OSRS236,
    .misc = RSCACHE_MISC_SLOTS_OSRS236,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS236,
};
