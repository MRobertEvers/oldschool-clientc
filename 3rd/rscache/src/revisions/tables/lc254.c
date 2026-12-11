/*
 * Revision table: lc254. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("lc254") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_LC254) give a profile whose
 * `rev` points here.
 *
 * LostCity revision 254 — the old-generation reference the client boots by
 * default (`cache254.lostcity`, manifests/manifest_rs254lc.ini).
 *
 * Jagfile container: config records live in ".dat"/".idx" pairs inside the
 * config jagfile rather than in JS5 groups, strings are newline terminated
 * rather than NUL terminated, and ids are narrow: the _jag_ forms its slots
 * name.
 *
 * game=rs2: dat1 classic and RS2/main are one continuous lineage across the
 * container change.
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

const struct RSCache_Rev RSCACHE_REV_LC254 = {
    .name = "lc254",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT1,
    .revision = 254,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_LC254,
    .gfx = RSCACHE_GFX_SLOTS_LC254,
    .anim = RSCACHE_ANIM_SLOTS_LC254,
    .music = RSCACHE_MUSIC_SLOTS_LC254,
    .model = RSCACHE_MODEL_SLOTS_LC254,
    .seq = RSCACHE_SEQ_SLOTS_LC254,
    .obj = RSCACHE_OBJ_SLOTS_LC254,
    .npc = RSCACHE_NPC_SLOTS_LC254,
    .loc = RSCACHE_LOC_SLOTS_LC254,
    .misc = RSCACHE_MISC_SLOTS_LC254,
    .cs2 = RSCACHE_CS2_SLOTS_LC254,
};
