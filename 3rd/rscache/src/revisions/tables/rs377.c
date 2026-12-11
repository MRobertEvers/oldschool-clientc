/*
 * Revision table: rs377. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat1Rs377() points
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

const struct RSCache_Rev RSCACHE_REV_RS377 = {
    .name = "rs377",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT1,
    .revision = 377,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS377,
    .gfx = RSCACHE_GFX_SLOTS_RS377,
    .anim = RSCACHE_ANIM_SLOTS_RS377,
    .music = RSCACHE_MUSIC_SLOTS_RS377,
    .model = RSCACHE_MODEL_SLOTS_RS377,
    .seq = RSCACHE_SEQ_SLOTS_RS377,
    .obj = RSCACHE_OBJ_SLOTS_RS377,
    .npc = RSCACHE_NPC_SLOTS_RS377,
    .loc = RSCACHE_LOC_SLOTS_RS377,
    .misc = RSCACHE_MISC_SLOTS_RS377,
    .cs2 = RSCACHE_CS2_SLOTS_RS377,
};
