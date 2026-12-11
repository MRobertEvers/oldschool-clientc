/*
 * Revision table: osrs230. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat2Osrs230() points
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

const struct RSCache_Rev RSCACHE_REV_OSRS230 = {
    .name = "osrs230",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 230,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS230,
    .gfx = RSCACHE_GFX_SLOTS_OSRS230,
    .anim = RSCACHE_ANIM_SLOTS_OSRS230,
    .music = RSCACHE_MUSIC_SLOTS_OSRS230,
    .model = RSCACHE_MODEL_SLOTS_OSRS230,
    .seq = RSCACHE_SEQ_SLOTS_OSRS230,
    .obj = RSCACHE_OBJ_SLOTS_OSRS230,
    .npc = RSCACHE_NPC_SLOTS_OSRS230,
    .loc = RSCACHE_LOC_SLOTS_OSRS230,
    .misc = RSCACHE_MISC_SLOTS_OSRS230,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS230,
};
