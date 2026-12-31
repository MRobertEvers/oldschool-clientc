/*
 * Revision table: osrs227. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs227") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS227) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 227 (`cache.osrs227`, tools/fetch_cache_osrs.sh 227): an RSProx
 * recording of this revision replays against its own cache, and its
 * boot is refused without a table. Every slot is what the deleted
 * game-revision derivation chose for 227 (test_*_forms check it against
 * the verbatim oracle), and `cachepack verify --rev osrs227` on the cache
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

const struct RSCache_Rev RSCACHE_REV_OSRS227 = {
    .name = "osrs227",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 227,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS227,
    .gfx = RSCACHE_GFX_SLOTS_OSRS227,
    .anim = RSCACHE_ANIM_SLOTS_OSRS227,
    .music = RSCACHE_MUSIC_SLOTS_OSRS227,
    .model = RSCACHE_MODEL_SLOTS_OSRS227,
    .seq = RSCACHE_SEQ_SLOTS_OSRS227,
    .obj = RSCACHE_OBJ_SLOTS_OSRS227,
    .npc = RSCACHE_NPC_SLOTS_OSRS227,
    .loc = RSCACHE_LOC_SLOTS_OSRS227,
    .misc = RSCACHE_MISC_SLOTS_OSRS227,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS227,
};
