/*
 * Revision table: osrs243. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs243") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS243) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 243 (`cache.osrs243`, OpenRS2 #2778, 2026-12-01; the first 243
 * cache was #2777, 2026-11-25). Fetched by tools/fetch_cache_osrs243.sh.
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

const struct RSCache_Rev RSCACHE_REV_OSRS243 = {
    .name = "osrs243",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 243,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS243,
    .gfx = RSCACHE_GFX_SLOTS_OSRS243,
    .anim = RSCACHE_ANIM_SLOTS_OSRS243,
    .music = RSCACHE_MUSIC_SLOTS_OSRS243,
    .model = RSCACHE_MODEL_SLOTS_OSRS243,
    .seq = RSCACHE_SEQ_SLOTS_OSRS243,
    .obj = RSCACHE_OBJ_SLOTS_OSRS243,
    .npc = RSCACHE_NPC_SLOTS_OSRS243,
    .loc = RSCACHE_LOC_SLOTS_OSRS243,
    .misc = RSCACHE_MISC_SLOTS_OSRS243,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS243,
};
