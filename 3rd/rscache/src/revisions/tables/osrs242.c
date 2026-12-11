/*
 * Revision table: osrs242. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs242") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS242) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 242 (`cache.osrs242`, OpenRS2 #2772, 2026-11-18; first taken
 * as #2757, 2026-11-06). Fetched by tools/fetch_cache_osrs242.sh. The repo's
 * default cache.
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

const struct RSCache_Rev RSCACHE_REV_OSRS242 = {
    .name = "osrs242",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 242,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS242,
    .gfx = RSCACHE_GFX_SLOTS_OSRS242,
    .anim = RSCACHE_ANIM_SLOTS_OSRS242,
    .music = RSCACHE_MUSIC_SLOTS_OSRS242,
    .model = RSCACHE_MODEL_SLOTS_OSRS242,
    .seq = RSCACHE_SEQ_SLOTS_OSRS242,
    .obj = RSCACHE_OBJ_SLOTS_OSRS242,
    .npc = RSCACHE_NPC_SLOTS_OSRS242,
    .loc = RSCACHE_LOC_SLOTS_OSRS242,
    .misc = RSCACHE_MISC_SLOTS_OSRS242,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS242,
};
