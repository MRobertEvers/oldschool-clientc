/*
 * Revision table: rs643. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat2Rs643() points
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

const struct RSCache_Rev RSCACHE_REV_RS643 = {
    .name = "rs643",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 643,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS643,
    .gfx = RSCACHE_GFX_SLOTS_RS643,
    .anim = RSCACHE_ANIM_SLOTS_RS643,
    .music = RSCACHE_MUSIC_SLOTS_RS643,
    .model = RSCACHE_MODEL_SLOTS_RS643,
    .seq = RSCACHE_SEQ_SLOTS_RS643,
    .obj = RSCACHE_OBJ_SLOTS_RS643,
    .npc = RSCACHE_NPC_SLOTS_RS643,
    .loc = RSCACHE_LOC_SLOTS_RS643,
    .misc = RSCACHE_MISC_SLOTS_RS643,
    .cs2 = RSCACHE_CS2_SLOTS_RS643,
};
