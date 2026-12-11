/*
 * Revision table: osrs232. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs232") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS232) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 232.
 *
 * Cache-side deltas vs 231:
 *   - model V2/V3 gain an optional faceZOffsets section (gate byte + faceCount
 *     signed bytes)
 *   - loc opcode 91 sound-distance-fade curve (already under OSRS_220 gate)
 *   - seq opcode 16 verticalOffset (already in SEQUENCE_V3)
 *   - sprites: non-zero palette index is opaque even when FLAG_ALPHA is set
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

const struct RSCache_Rev RSCACHE_REV_OSRS232 = {
    .name = "osrs232",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 232,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS232,
    .gfx = RSCACHE_GFX_SLOTS_OSRS232,
    .anim = RSCACHE_ANIM_SLOTS_OSRS232,
    .music = RSCACHE_MUSIC_SLOTS_OSRS232,
    .model = RSCACHE_MODEL_SLOTS_OSRS232,
    .seq = RSCACHE_SEQ_SLOTS_OSRS232,
    .obj = RSCACHE_OBJ_SLOTS_OSRS232,
    .npc = RSCACHE_NPC_SLOTS_OSRS232,
    .loc = RSCACHE_LOC_SLOTS_OSRS232,
    .misc = RSCACHE_MISC_SLOTS_OSRS232,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS232,
};
