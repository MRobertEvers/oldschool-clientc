/*
 * Revision table: osrs238. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs238") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS238) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 238.
 *
 * Cache-side deltas vs 237:
 *   - obj opcode 15 tradeable=false; opcode 65 means geTradeable
 *   - worldmap MapSquare/Zone no longer carry groupId/fileId
 *   - worldmap details/compositemap looked up by archive id when unnamed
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

const struct RSCache_Rev RSCACHE_REV_OSRS238 = {
    .name = "osrs238",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 238,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS238,
    .gfx = RSCACHE_GFX_SLOTS_OSRS238,
    .anim = RSCACHE_ANIM_SLOTS_OSRS238,
    .music = RSCACHE_MUSIC_SLOTS_OSRS238,
    .model = RSCACHE_MODEL_SLOTS_OSRS238,
    .seq = RSCACHE_SEQ_SLOTS_OSRS238,
    .obj = RSCACHE_OBJ_SLOTS_OSRS238,
    .npc = RSCACHE_NPC_SLOTS_OSRS238,
    .loc = RSCACHE_LOC_SLOTS_OSRS238,
    .misc = RSCACHE_MISC_SLOTS_OSRS238,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS238,
};
