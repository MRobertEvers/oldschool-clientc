#include "revisions.h"

#include "../datatypes/clientscript.h"
#include "../datatypes/dat2_component.h"
#include "../datatypes/dat2_config_loc.h"
#include "../datatypes/dat2_config_sequence.h"

/*
 * OldSchool revision 1 — the 16 February 2013 launch build (`cache.osrs1`,
 * OpenRS2 runescape cache 241). A 2007-era engine on the JS5 container.
 *
 * Reference: the launch client's own decoders (Lost City's refactor of the
 * OS1 client, `jagex3/config`, `jagex3/js5`, `jagex3/dash3d`, ...), compared
 * opcode by opcode with the C bodies and measured over every record of the
 * cache by test/test_osrs1.c.
 *
 * Revision 1 sits below every OldSchool era gate, so most types need no pin:
 * the gates already pick the old side (npc head icon a u16, map terrain u8
 * and loc archives XTEA'd, texture records in the multi-sprite V1 shape,
 * sprites without the opaque-index flag, frame/framemap/font-metric V1).
 * Those were checked, not assumed: npc, obj, spotanim, idk, flo/flu, inv,
 * enum, varbit, varp, framemap, frame, model, sprite, texture, font metrics,
 * map terrain and locs all consume every record exactly as they stand.
 *
 * Pinned, because this build's stream differs from every existing codec:
 *
 *   loc          78/79 carry no trailing retain byte (the Kronos build's
 *                quirk is the same shape, but 230-era OSRS reads one, and the
 *                pre-220 gate alone still reads it): LOC_OSRS1.
 *   sequence     V1 (13 = count, then a u24 per frame sound), stated rather
 *                than left to the 220 gate so a future gate cannot move it.
 *   component    IF3 without the four size/position mode bytes, no type-0
 *                no-click-through byte, a type-5 tiling byte with no alpha,
 *                no type-6 trailing short, no type-9 line direction:
 *                DAT2_COMPONENT_OSRS1.
 *   clientscript the launch container: a 12-byte trailer (u32 op count, four
 *                u16 local/argument counts), no switch tables, byte operands
 *                for opcodes >= 100 and 21/38/39: CLIENTSCRIPT_OSRS1.
 */

struct RSCache
RSCache_ProfileDat2Osrs1(void)
{
    struct RSCache cache = RSCache_ProfileZero();

    cache.game = RSCACHE_GAME_OLDSCHOOL;
    cache.epoch = RSCACHE_EPOCH_DAT2;
    cache.revision = 1;
    cache.quirks = RSCACHE_QUIRK_NONE;

    cache.codec[RSCACHE_TYPE_LOC] = RSCACHE_CODEC_LOC_OSRS1;
    cache.codec[RSCACHE_TYPE_SEQUENCE] = RSCACHE_CODEC_SEQUENCE_V1;
    cache.codec[RSCACHE_TYPE_COMPONENT] = RSCACHE_CODEC_DAT2_COMPONENT_OSRS1;
    cache.codec[RSCACHE_TYPE_CLIENTSCRIPT] = RSCACHE_CODEC_CLIENTSCRIPT_OSRS1;

    return cache;
}
