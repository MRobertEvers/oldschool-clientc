/*
 * Revision table: osrs226. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs226") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS226) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 226 (`cache.osrs226`, tools/fetch_cache_osrs.sh 226): an RSProx
 * recording of this revision replays against its own cache, and its
 * boot is refused without a table. Every slot is what the deleted
 * game-revision derivation chose for 226 (test_*_forms check it against
 * the verbatim oracle), and `cachepack verify --rev osrs226` on the cache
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

const struct RSCache_Rev RSCACHE_REV_OSRS226 = {
    .name = "osrs226",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 226,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS226,
    .gfx = RSCACHE_GFX_SLOTS_OSRS226,
    .anim = RSCACHE_ANIM_SLOTS_OSRS226,
    .music = RSCACHE_MUSIC_SLOTS_OSRS226,
    .model = RSCACHE_MODEL_SLOTS_OSRS226,
    .seq = RSCACHE_SEQ_SLOTS_OSRS226,
    .obj = RSCACHE_OBJ_SLOTS_OSRS226,
    .npc = RSCACHE_NPC_SLOTS_OSRS226,
    .loc = RSCACHE_LOC_SLOTS_OSRS226,
    .misc = RSCACHE_MISC_SLOTS_OSRS226,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS226,
};
