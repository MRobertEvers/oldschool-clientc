/*
 * Revision table: rs634_void. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat2Void634() points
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

const struct RSCache_Rev RSCACHE_REV_RS634_VOID = {
    .name = "rs634_void",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 634,
    .quirks = RSCACHE_QUIRK_VOID_RS634_NO_XTEAS,
    .sound = RSCACHE_SOUND_SLOTS_RS634_VOID,
    .gfx = RSCACHE_GFX_SLOTS_RS634_VOID,
    .anim = RSCACHE_ANIM_SLOTS_RS634_VOID,
    .music = RSCACHE_MUSIC_SLOTS_RS634_VOID,
    .model = RSCACHE_MODEL_SLOTS_RS634_VOID,
    .seq = RSCACHE_SEQ_SLOTS_RS634_VOID,
    .obj = RSCACHE_OBJ_SLOTS_RS634_VOID,
    .npc = RSCACHE_NPC_SLOTS_RS634_VOID,
    .loc = RSCACHE_LOC_SLOTS_RS634_VOID,
    .misc = RSCACHE_MISC_SLOTS_RS634_VOID,
    .cs2 = RSCACHE_CS2_SLOTS_RS634_VOID,
};
