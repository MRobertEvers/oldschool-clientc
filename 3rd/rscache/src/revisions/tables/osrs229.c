/*
 * Revision table: osrs229. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs229") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS229) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 229 (`cache.osrs229`, tools/fetch_cache_osrs.sh 229): an RSProx
 * recording of this revision replays against its own cache, and its
 * boot is refused without a table. Every slot is what the deleted
 * game-revision derivation chose for 229 (test_*_forms check it against
 * the verbatim oracle), and `cachepack verify --rev osrs229` on the cache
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

const struct RSCache_Rev RSCACHE_REV_OSRS229 = {
    .name = "osrs229",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 229,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS229,
    .gfx = RSCACHE_GFX_SLOTS_OSRS229,
    .anim = RSCACHE_ANIM_SLOTS_OSRS229,
    .music = RSCACHE_MUSIC_SLOTS_OSRS229,
    .model = RSCACHE_MODEL_SLOTS_OSRS229,
    .seq = RSCACHE_SEQ_SLOTS_OSRS229,
    .obj = RSCACHE_OBJ_SLOTS_OSRS229,
    .npc = RSCACHE_NPC_SLOTS_OSRS229,
    .loc = RSCACHE_LOC_SLOTS_OSRS229,
    .misc = RSCACHE_MISC_SLOTS_OSRS229,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS229,
};
