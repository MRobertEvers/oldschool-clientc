/*
 * Revision table: osrs184. Data only -- every slot stated, no logic
 * (make check-forms). The profile function RSCache_ProfileDat2Osrs184() points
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

const struct RSCache_Rev RSCACHE_REV_OSRS184 = {
    .name = "osrs184",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 184,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS184,
    .gfx = RSCACHE_GFX_SLOTS_OSRS184,
    .anim = RSCACHE_ANIM_SLOTS_OSRS184,
    .music = RSCACHE_MUSIC_SLOTS_OSRS184,
    .model = RSCACHE_MODEL_SLOTS_OSRS184,
    .seq = RSCACHE_SEQ_SLOTS_OSRS184,
    .obj = RSCACHE_OBJ_SLOTS_OSRS184,
    .npc = RSCACHE_NPC_SLOTS_OSRS184,
    .loc = RSCACHE_LOC_SLOTS_OSRS184,
    .misc = RSCACHE_MISC_SLOTS_OSRS184,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS184,
};
