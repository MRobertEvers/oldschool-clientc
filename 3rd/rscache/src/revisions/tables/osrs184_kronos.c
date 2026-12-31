/*
 * Revision table: osrs184_kronos. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs184_kronos") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS184_KRONOS) give a profile whose
 * `rev` points here.
 *
 * OSRS revision 184, Kronos client flavour (`cache.kronos`).
 *
 * Two things make this table worth declaring rather than detecting:
 *
 *  1. It is the only table that states RSCACHE_QUIRK_KRONOS. The Kronos client
 *     writes loc opcodes 78/79 without the ambient_sound_retain byte a stock
 *     client of the same revision emits. That is a *client build* difference,
 *     not a revision-ordered one, so it is a form of its own
 *     (loc_osrs_kronos_v1) named only here; no form tests the quirk.
 *
 *  2. At 184 it predates every modern layout change, so it names the oldest
 *     OldSchool forms: seq_osrs_v1, pre-220 loc payloads, pre-210 npc head
 *     icons. Its interfaces reference-table revision is 997.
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

const struct RSCache_Rev RSCACHE_REV_OSRS184_KRONOS = {
    .name = "osrs184_kronos",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 184,
    .quirks = RSCACHE_QUIRK_KRONOS,
    .sound = RSCACHE_SOUND_SLOTS_OSRS184_KRONOS,
    .gfx = RSCACHE_GFX_SLOTS_OSRS184_KRONOS,
    .anim = RSCACHE_ANIM_SLOTS_OSRS184_KRONOS,
    .music = RSCACHE_MUSIC_SLOTS_OSRS184_KRONOS,
    .model = RSCACHE_MODEL_SLOTS_OSRS184_KRONOS,
    .seq = RSCACHE_SEQ_SLOTS_OSRS184_KRONOS,
    .obj = RSCACHE_OBJ_SLOTS_OSRS184_KRONOS,
    .npc = RSCACHE_NPC_SLOTS_OSRS184_KRONOS,
    .loc = RSCACHE_LOC_SLOTS_OSRS184_KRONOS,
    .misc = RSCACHE_MISC_SLOTS_OSRS184_KRONOS,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS184_KRONOS,
};
