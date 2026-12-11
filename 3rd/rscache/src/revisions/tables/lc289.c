/*
 * Revision table: lc289. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat1Lc289() points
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

const struct RSCache_Rev RSCACHE_REV_LC289 = {
    .name = "lc289",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT1,
    .revision = 289,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_LC289,
    .gfx = RSCACHE_GFX_SLOTS_LC289,
    .anim = RSCACHE_ANIM_SLOTS_LC289,
    .music = RSCACHE_MUSIC_SLOTS_LC289,
    .model = RSCACHE_MODEL_SLOTS_LC289,
    .seq = RSCACHE_SEQ_SLOTS_LC289,
    .obj = RSCACHE_OBJ_SLOTS_LC289,
    .npc = RSCACHE_NPC_SLOTS_LC289,
    .loc = RSCACHE_LOC_SLOTS_LC289,
    .misc = RSCACHE_MISC_SLOTS_LC289,
    .cs2 = RSCACHE_CS2_SLOTS_LC289,
};
