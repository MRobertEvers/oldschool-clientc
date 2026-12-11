/*
 * Revision table: osrs237. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs237") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS237) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 237 — the large format break.
 *
 * Cache-side deltas vs 236:
 *   - EntityOps (sub-ops / conditional ops) on npc, loc, obj
 *   - 32-bit model id opcodes alongside the existing u16 forms
 *   - params opcode 249 type byte 2 = 8-byte long
 *   - clientscript 16-byte trailer with long locals/args + LCONST
 *   - component type-6 model ids already gated at 237 in dat2_component
 *   - map locs stored plain (no XTEA): misc.map_locs is map_locs_plain_v1
 *     (RSCache_MapLocsEncrypted)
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

const struct RSCache_Rev RSCACHE_REV_OSRS237 = {
    .name = "osrs237",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 237,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS237,
    .gfx = RSCACHE_GFX_SLOTS_OSRS237,
    .anim = RSCACHE_ANIM_SLOTS_OSRS237,
    .music = RSCACHE_MUSIC_SLOTS_OSRS237,
    .model = RSCACHE_MODEL_SLOTS_OSRS237,
    .seq = RSCACHE_SEQ_SLOTS_OSRS237,
    .obj = RSCACHE_OBJ_SLOTS_OSRS237,
    .npc = RSCACHE_NPC_SLOTS_OSRS237,
    .loc = RSCACHE_LOC_SLOTS_OSRS237,
    .misc = RSCACHE_MISC_SLOTS_OSRS237,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS237,
};
