/*
 * Revision table: osrs234. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs234") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS234) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 234.
 *
 * Cache-side deltas vs 233:
 *   - npc opcode 129 unknown1 (payload-free flag)
 *   - loc opcode 94 unknown1 (payload-free flag under OSRS; RS2 still uses it
 *     as contour_ground_type = 4)
 *   - seq opcode 19 soundsCrossWorldView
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

const struct RSCache_Rev RSCACHE_REV_OSRS234 = {
    .name = "osrs234",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 234,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS234,
    .gfx = RSCACHE_GFX_SLOTS_OSRS234,
    .anim = RSCACHE_ANIM_SLOTS_OSRS234,
    .music = RSCACHE_MUSIC_SLOTS_OSRS234,
    .model = RSCACHE_MODEL_SLOTS_OSRS234,
    .seq = RSCACHE_SEQ_SLOTS_OSRS234,
    .obj = RSCACHE_OBJ_SLOTS_OSRS234,
    .npc = RSCACHE_NPC_SLOTS_OSRS234,
    .loc = RSCACHE_LOC_SLOTS_OSRS234,
    .misc = RSCACHE_MISC_SLOTS_OSRS234,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS234,
};
