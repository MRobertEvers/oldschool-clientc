/*
 * Revision table: osrs1. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("osrs1") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_OSRS1) give a profile whose `rev`
 * points here.
 *
 * OldSchool revision 1 -- the 16 February 2013 launch build (`cache.osrs1`,
 * OpenRS2 runescape cache 241): the identity (oldschool, dat2, 1, no
 * quirks). A 2007-era engine on the JS5 container.
 *
 * Reference: the launch client's own decoders (Lost City's refactor of the
 * OS1 client, `jagex3/config`, `jagex3/js5`, `jagex3/dash3d`, ...), compared
 * opcode by opcode with the forms and measured over every record of the
 * cache by test/test_osrs1.c.
 *
 * Most slots are osrs184's: revision 1 predates every OldSchool layout
 * change the tables know (npc head icon a u16, map terrain u8 and loc
 * archives XTEA'd, texture records in the multi-sprite v1 shape, sprites
 * without the opaque-index flag, frame / framemap / font-metric v1). Those
 * were checked, not assumed: npc, obj, spotanim, idk, flo/flu, inv, enum,
 * varbit, varp, framemap, frame, model, sprite, texture, font metrics, map
 * terrain and locs all consume every record exactly. Its own:
 *
 *   loc           loc_osrs_kronos_v1: 78/79 carry no retain byte (the same
 *                 shape as stock 184's, which osrs184.c also names).
 *   seq           seq_osrs_v1 (13 = count, then a u24 per frame sound).
 *   component     component_osrs_launch_v1: IF3 without the four mode
 *                 bytes, no type-0 no-click-through byte, a type-5 tiling
 *                 byte with no alpha, no type-6 trailing short, no type-9
 *                 line direction.
 *   clientscript  clientscript_launch_v1: a fixed 12-byte trailer (u32 op
 *                 count, four u16 local / argument counts), no switch
 *                 tables, byte operands for opcodes >= 100 and 21/38/39.
 *   cs2           cs2_commands_launch_v1: the launch ScriptRunner's shapes
 *                 for the commands that changed after it (the cs2vm2
 *                 dialect OSRS_1's _V1 families).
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

const struct RSCache_Rev RSCACHE_REV_OSRS1 = {
    .name = "osrs1",
    .game = RSCACHE_GAME_OLDSCHOOL,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 1,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_OSRS1,
    .gfx = RSCACHE_GFX_SLOTS_OSRS1,
    .anim = RSCACHE_ANIM_SLOTS_OSRS1,
    .music = RSCACHE_MUSIC_SLOTS_OSRS1,
    .model = RSCACHE_MODEL_SLOTS_OSRS1,
    .seq = RSCACHE_SEQ_SLOTS_OSRS1,
    .obj = RSCACHE_OBJ_SLOTS_OSRS1,
    .npc = RSCACHE_NPC_SLOTS_OSRS1,
    .loc = RSCACHE_LOC_SLOTS_OSRS1,
    .misc = RSCACHE_MISC_SLOTS_OSRS1,
    .cs2 = RSCACHE_CS2_SLOTS_OSRS1,
};
