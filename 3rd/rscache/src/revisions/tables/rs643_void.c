/*
 * Revision table: rs643_void. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("rs643_void") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_RS643_VOID) give a profile whose
 * `rev` points here.
 *
 * `cache.void634` booted as revision 643 (manifests/manifest_rs634void.ini:
 * game=rs2 epoch=dat2 revision=643 quirks=void_rs634_no_xteas). The 643
 * revision with the Void repack's plaintext map locs: every slot is 643's (the
 * quirk only says there are no map keys to want), so the table is rs643's with
 * the quirk stated.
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

const struct RSCache_Rev RSCACHE_REV_RS643_VOID = {
    .name = "rs643_void",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 643,
    .quirks = RSCACHE_QUIRK_VOID_RS634_NO_XTEAS,
    .sound = RSCACHE_SOUND_SLOTS_RS643_VOID,
    .gfx = RSCACHE_GFX_SLOTS_RS643_VOID,
    .anim = RSCACHE_ANIM_SLOTS_RS643_VOID,
    .music = RSCACHE_MUSIC_SLOTS_RS643_VOID,
    .model = RSCACHE_MODEL_SLOTS_RS643_VOID,
    .seq = RSCACHE_SEQ_SLOTS_RS643_VOID,
    .obj = RSCACHE_OBJ_SLOTS_RS643_VOID,
    .npc = RSCACHE_NPC_SLOTS_RS643_VOID,
    .loc = RSCACHE_LOC_SLOTS_RS643_VOID,
    .misc = RSCACHE_MISC_SLOTS_RS643_VOID,
    .cs2 = RSCACHE_CS2_SLOTS_RS643_VOID,
};
