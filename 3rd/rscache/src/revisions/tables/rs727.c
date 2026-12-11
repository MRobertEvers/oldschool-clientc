/*
 * Revision table: rs727. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat2Rs727() points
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

const struct RSCache_Rev RSCACHE_REV_RS727 = {
    .name = "rs727",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 727,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS727,
    .gfx = RSCACHE_GFX_SLOTS_RS727,
    .anim = RSCACHE_ANIM_SLOTS_RS727,
    .music = RSCACHE_MUSIC_SLOTS_RS727,
    .model = RSCACHE_MODEL_SLOTS_RS727,
    .seq = RSCACHE_SEQ_SLOTS_RS727,
    .obj = RSCACHE_OBJ_SLOTS_RS727,
    .npc = RSCACHE_NPC_SLOTS_RS727,
    .loc = RSCACHE_LOC_SLOTS_RS727,
    .misc = RSCACHE_MISC_SLOTS_RS727,
    .cs2 = RSCACHE_CS2_SLOTS_RS727,
};
