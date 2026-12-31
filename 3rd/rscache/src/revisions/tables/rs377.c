/*
 * Revision table: rs377. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("rs377") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_RS377) give a profile whose
 * `rev` points here.
 *
 * RS2 revision 377 on the jagfile container (`cache.rs377`): the identity
 * (rs2, dat1, 377, no quirks).
 *
 * dat1 like lc254 -- config records in the config jagfile, newline-terminated
 * strings, narrow ids -- and every config slot is lc254's. It differs in its
 * sound effects: 377 is past the rt4 mixer rewrite, so a synth record is
 * synth_v2 (the trailing filter, since 289) packed in the dat1 bank and mixed
 * with synth_mix_v2. Its models keep the stamp sniff the pre-table code gave
 * every profile (no census of cache.rs377 has narrowed it to OB2 only).
 *
 * Every slot is what the pre-table derivation (the per-area if-ladders) gave
 * this identity; test_revs pins them.
 *
 * manifests/manifest_rs377lc.ini boots cache.rs377 under revision=254 (the
 * lc254 UI and protocol); this profile is for callers that state 377.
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

const struct RSCache_Rev RSCACHE_REV_RS377 = {
    .name = "rs377",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT1,
    .revision = 377,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS377,
    .gfx = RSCACHE_GFX_SLOTS_RS377,
    .anim = RSCACHE_ANIM_SLOTS_RS377,
    .music = RSCACHE_MUSIC_SLOTS_RS377,
    .model = RSCACHE_MODEL_SLOTS_RS377,
    .seq = RSCACHE_SEQ_SLOTS_RS377,
    .obj = RSCACHE_OBJ_SLOTS_RS377,
    .npc = RSCACHE_NPC_SLOTS_RS377,
    .loc = RSCACHE_LOC_SLOTS_RS377,
    .misc = RSCACHE_MISC_SLOTS_RS377,
    .cs2 = RSCACHE_CS2_SLOTS_RS377,
};
