/*
 * Revision table: osrs225. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs225") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS225) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 225 (`cache.osrs225`, tools/fetch_cache_osrs.sh 225): an RSProx
 * recording of this revision replays against its own cache, and its
 * boot is refused without a table. Every slot is what the deleted
 * game-revision derivation chose for 225 (test_*_forms check it against
 * the verbatim oracle), and `cachepack verify --rev osrs225` on the cache
 * is what proves the bytes.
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

const struct RSCache_Rev RSCACHE_REV_OSRS225 = {
    .name = "osrs225",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 225,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS225,
    .gfx = RSCACHE_GFX_SLOTS_OSRS225,
    .anim = RSCACHE_ANIM_SLOTS_OSRS225,
    .music = RSCACHE_MUSIC_SLOTS_OSRS225,
    .model = RSCACHE_MODEL_SLOTS_OSRS225,
    .seq = RSCACHE_SEQ_SLOTS_OSRS225,
    .obj = RSCACHE_OBJ_SLOTS_OSRS225,
    .npc = RSCACHE_NPC_SLOTS_OSRS225,
    .loc = RSCACHE_LOC_SLOTS_OSRS225,
    .misc = RSCACHE_MISC_SLOTS_OSRS225,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS225,
};
