/*
 * Revision table: osrs184_kronos. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat2Osrs184Kronos() points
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

const struct RSCache_Rev RSCACHE_REV_OSRS184_KRONOS = {
    .name = "osrs184_kronos",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 184,
    .quirks = RSCACHE_QUIRK_KRONOS,
    .sound = RSCACHE_SOUND_SLOTS_OSRS184_KRONOS,
    .gfx = RSCACHE_GFX_SLOTS_OSRS184_KRONOS,
    .anim = RSCACHE_ANIM_SLOTS_OSRS184_KRONOS,
    .music = RSCACHE_MUSIC_SLOTS_OSRS184_KRONOS,
    .model = RSCACHE_MODEL_SLOTS_OSRS184_KRONOS,
    .seq = RSCACHE_SEQ_SLOTS_OSRS184_KRONOS,
    .obj = RSCACHE_OBJ_SLOTS_OSRS184_KRONOS,
    .npc = RSCACHE_NPC_SLOTS_OSRS184_KRONOS,
    .loc = RSCACHE_LOC_SLOTS_OSRS184_KRONOS,
    .misc = RSCACHE_MISC_SLOTS_OSRS184_KRONOS,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS184_KRONOS,
};
