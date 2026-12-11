/*
 * Revision table: lc245_2. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat1Lc245_2() points
 * `struct RSCache::rev` here.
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

const struct RSCache_Rev RSCACHE_REV_LC245_2 = {
    .name = "lc245_2",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT1,
    .revision = 245,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_LC245_2,
    .gfx = RSCACHE_GFX_SLOTS_LC245_2,
    .anim = RSCACHE_ANIM_SLOTS_LC245_2,
    .music = RSCACHE_MUSIC_SLOTS_LC245_2,
    .model = RSCACHE_MODEL_SLOTS_LC245_2,
    .seq = RSCACHE_SEQ_SLOTS_LC245_2,
    .obj = RSCACHE_OBJ_SLOTS_LC245_2,
    .npc = RSCACHE_NPC_SLOTS_LC245_2,
    .loc = RSCACHE_LOC_SLOTS_LC245_2,
    .misc = RSCACHE_MISC_SLOTS_LC245_2,
    .cs2 = RSCACHE_CS2_SLOTS_LC245_2,
};
