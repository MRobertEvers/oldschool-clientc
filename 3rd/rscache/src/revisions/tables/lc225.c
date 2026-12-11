/*
 * Revision table: lc225. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("lc225") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_LC225) give a profile whose
 * `rev` points here.
 *
 * LostCity revision 225 (May 2004) -- the world manifests/manifest_rs225lc.ini
 * boots, streamed off a 2004scapeServer checkout at ENGINE_REVISION=225.
 *
 * Its configs, maps, sprites, fonts and textures are the 2004 formats the
 * 245.2 profile decodes; one record is not: the interface component
 * (LostCity_JavaClient branch 225, Component.unpack) has no alpha byte, a
 * one-byte child count, no `swappable` inventory flag and two colours after a
 * rect's or text's colour where 245.2 has three. That is the form
 * component_jag_v1, which the lc225 revision table names (misc.component_jag).
 *
 * The models and animations of this era are not idx1 / idx2 files at all but
 * streams in the `models` jag archive; the client's cache source answers them
 * in the later layout (src/platform/platform_x_io_jag.h), so no form here
 * sees the difference.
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

const struct RSCache_Rev RSCACHE_REV_LC225 = {
    .name = "lc225",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT1,
    .revision = 225,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_LC225,
    .gfx = RSCACHE_GFX_SLOTS_LC225,
    .anim = RSCACHE_ANIM_SLOTS_LC225,
    .music = RSCACHE_MUSIC_SLOTS_LC225,
    .model = RSCACHE_MODEL_SLOTS_LC225,
    .seq = RSCACHE_SEQ_SLOTS_LC225,
    .obj = RSCACHE_OBJ_SLOTS_LC225,
    .npc = RSCACHE_NPC_SLOTS_LC225,
    .loc = RSCACHE_LOC_SLOTS_LC225,
    .misc = RSCACHE_MISC_SLOTS_LC225,
    .cs2 = RSCACHE_CS2_SLOTS_LC225,
};
