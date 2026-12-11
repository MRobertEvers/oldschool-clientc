/*
 * Revision table: rs530. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("rs530") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_RS530) give a profile whose
 * `rev` points here.
 *
 * RuneScape 2, rev 530 — the January 2009 source cache for the marked
 * 2009scape Summoning lane.
 *
 * The boundary declarations here are the important part.  Revision 530 is the
 * first framemap_v3 build, but it is still a frame_v1 build (frame_v2 starts at
 * 610).  In particular, do not give its table rs643's frame_v2 slot: doing so
 * consumes a byte which is not present and shifts every transform in the
 * archive.
 *
 * Sequence and obj are different streams from both contemporary OldSchool and
 * the later RS2 branches: seq_rs2_v1 and obj_rs2_v1 are this table's (and
 * rs558's obj).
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

const struct RSCache_Rev RSCACHE_REV_RS530 = {
    .name = "rs530",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 530,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS530,
    .gfx = RSCACHE_GFX_SLOTS_RS530,
    .anim = RSCACHE_ANIM_SLOTS_RS530,
    .music = RSCACHE_MUSIC_SLOTS_RS530,
    .model = RSCACHE_MODEL_SLOTS_RS530,
    .seq = RSCACHE_SEQ_SLOTS_RS530,
    .obj = RSCACHE_OBJ_SLOTS_RS530,
    .npc = RSCACHE_NPC_SLOTS_RS530,
    .loc = RSCACHE_LOC_SLOTS_RS530,
    .misc = RSCACHE_MISC_SLOTS_RS530,
    .cs2 = RSCACHE_CS2_SLOTS_RS530,
};
