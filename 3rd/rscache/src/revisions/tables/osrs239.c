/*
 * Revision table: osrs239. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs239") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS239) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 239 (`cache.osrs239`, manifests/manifest_osrs239.ini).
 *
 * Past every gate from 231..238, plus:
 *   - obj opcode 160 stackable = 2
 *   - type-6 component model ids are i32 (gate 237)
 *   - map (lX_Z) archives are stored plain; no xteas.json is shipped (gate 237)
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

const struct RSCache_Rev RSCACHE_REV_OSRS239 = {
    .name = "osrs239",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 239,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS239,
    .gfx = RSCACHE_GFX_SLOTS_OSRS239,
    .anim = RSCACHE_ANIM_SLOTS_OSRS239,
    .music = RSCACHE_MUSIC_SLOTS_OSRS239,
    .model = RSCACHE_MODEL_SLOTS_OSRS239,
    .seq = RSCACHE_SEQ_SLOTS_OSRS239,
    .obj = RSCACHE_OBJ_SLOTS_OSRS239,
    .npc = RSCACHE_NPC_SLOTS_OSRS239,
    .loc = RSCACHE_LOC_SLOTS_OSRS239,
    .misc = RSCACHE_MISC_SLOTS_OSRS239,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS239,
};
