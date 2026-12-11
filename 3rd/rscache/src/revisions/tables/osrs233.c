/*
 * Revision table: osrs233. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs233") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS233) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 233.
 *
 * Format-identical to 230 for every datatype this library decodes. Texture
 * form texture_v2 is named by the revision table from 233 on;
 * map locs are still XTEA-encrypted (gate is OldSchool >= 237). Declared
 * separately so `revision=233` resolves to a real profile.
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

const struct RSCache_Rev RSCACHE_REV_OSRS233 = {
    .name = "osrs233",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 233,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS233,
    .gfx = RSCACHE_GFX_SLOTS_OSRS233,
    .anim = RSCACHE_ANIM_SLOTS_OSRS233,
    .music = RSCACHE_MUSIC_SLOTS_OSRS233,
    .model = RSCACHE_MODEL_SLOTS_OSRS233,
    .seq = RSCACHE_SEQ_SLOTS_OSRS233,
    .obj = RSCACHE_OBJ_SLOTS_OSRS233,
    .npc = RSCACHE_NPC_SLOTS_OSRS233,
    .loc = RSCACHE_LOC_SLOTS_OSRS233,
    .misc = RSCACHE_MISC_SLOTS_OSRS233,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS233,
};
