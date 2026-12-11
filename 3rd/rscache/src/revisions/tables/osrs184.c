/*
 * Revision table: osrs184. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs184") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS184) give a profile whose
 * `rev` points here.
 *
 * Stock OSRS revision 184: the identity (oldschool, dat2, 184, no quirks).
 *
 * Its own table because the Kronos build of 184 (rev_dat2_osrs184_kronos.c)
 * is a different client: Kronos writes loc opcodes 78/79 without the
 * ambient_sound_retain byte a stock client of the same revision writes, so a
 * stock 184 cache reads its locs with loc_osrs_v1, not loc_osrs_kronos_v1.
 * Every other slot is the Kronos table's: at 184 both predate every modern
 * layout gate (sequence v1, pre-220 loc payloads, pre-210 npc head icons).
 *
 * Every slot is what the pre-table derivation (the per-area if-ladders) gave
 * this identity; test_revs pins them.
 *
 * Note `cache.osrs184` is NOT read with this profile: that cache carries the
 * Kronos loc shape (EXCEPTIONS.md D9: its loc records consume exactly only with
 * the quirk), so it is opened as "kronos" / "osrs184_kronos".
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

const struct RSCache_Rev RSCACHE_REV_OSRS184 = {
    .name = "osrs184",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 184,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS184,
    .gfx = RSCACHE_GFX_SLOTS_OSRS184,
    .anim = RSCACHE_ANIM_SLOTS_OSRS184,
    .music = RSCACHE_MUSIC_SLOTS_OSRS184,
    .model = RSCACHE_MODEL_SLOTS_OSRS184,
    .seq = RSCACHE_SEQ_SLOTS_OSRS184,
    .obj = RSCACHE_OBJ_SLOTS_OSRS184,
    .npc = RSCACHE_NPC_SLOTS_OSRS184,
    .loc = RSCACHE_LOC_SLOTS_OSRS184,
    .misc = RSCACHE_MISC_SLOTS_OSRS184,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS184,
};
