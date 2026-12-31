/*
 * Revision table: rs634. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("rs634") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_RS634) give a profile whose
 * `rev` points here.
 *
 * RuneScape 2, rev 634 — the "void" 634 branch (`cache.void634`).
 *
 * game=rs2 epoch=dat2 revision=634. It sits between the RS2 tables that
 * already existed, and takes forms from both sides:
 *
 *   530 <= 558 < 634 < 643 <= 727
 *
 * Every slot was measured against `cache.void634` rather than assumed, using
 * exact consumption as the gate — a config record ends with opcode 0 at
 * exactly its file length, so a wrong payload width anywhere makes a record
 * miss its terminator. Per type, the whole cache, reading it with another
 * revision's forms and with this table's:
 *
 *   type      records   rs558      rs643      rs727      **this**
 *   npc        13,984   100.0%     100.0%      72.6%     100.0%
 *   obj        20,178    99.4%      22.5%      76.8%     100.0%
 *   loc        57,203    32.2%     100.0%      75.8%     100.0%
 *   seq        15,237   100.0%      70.4%     100.0%     100.0%
 *   spotanim    2,964   100.0%     100.0%      55.9%     100.0%
 *
 * No single other revision's forms read this cache: 643's obj form desyncs
 * every fifth record and 558's loc form two in three.
 *
 * ## Where each slot comes from
 *
 *   loc       loc_rs2_v2, 643's. The 530 form reads 18,401 of 57,203 locs;
 *             this reads all of them.
 *   obj       obj_rs2_v2, transcribed from the rev-634 client's item decoder
 *             (Class213.method1566): the 530 table plus opcodes 18, 132 and
 *             134. obj_rs2_v1 (530) has never heard of opcode 132 and stops
 *             there on 125 records; obj_rs2_v3 (build 670) reads model ids as
 *             varuint, which is not true until build 670, and misaligns 4,687.
 *   seq       seq_rs2_v2, 558's, for the same reason it is 558's: the
 *             payload-free opcodes 15/16/18 exist here and seq_rs2_v1 rejects
 *             them, stranding 4,516 records at their first opcode.
 *   npc       npc_rs2_v1. 634 is below build 669, so the base RS2 npc stream
 *             applies and reads every record exactly; npc_rs2_v2 (727's
 *             build-669 reading) costs 27%.
 *   spotanim  spotanim_osrs_v1: 100%; 727's spotanim_rs2_v1 reads 55.9%.
 *   frame     frame_v2, as 643: it starts at 610 and 634 is past it.
 *   framemap  framemap_v3, as every RS2 table from 530 up.
 *   flo       The RS2 lineage's overlay/underlay forms (misc.underlay /
 *             misc.overlay).
 *
 * ## Encoding
 *
 * The obj and npc forms write what they read (EXCEPTIONS.md B23), proven by
 * round trip only: no RS2 cache has been written and read back by a client.
 *
 * ## Two tables, because "void634" is a build and not a revision
 *
 * `cache.void634` is a private-server repack whose map locs were rewritten in
 * plaintext, so it ships no xteas.json. That is a property of how the cache
 * was built, not of revision 634 — a stock 634 cache is XTEA-keyed like every
 * RS2 dat2 cache from 414 up — so it is a second table (rs634_void,
 * RSCACHE_QUIRK_VOID_RS634_NO_XTEAS, misc.map_locs plain) rather than being
 * baked into the revision. "rs634" / "634" is the revision; "void634" is that
 * cache.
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

const struct RSCache_Rev RSCACHE_REV_RS634 = {
    .name = "rs634",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 634,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS634,
    .gfx = RSCACHE_GFX_SLOTS_RS634,
    .anim = RSCACHE_ANIM_SLOTS_RS634,
    .music = RSCACHE_MUSIC_SLOTS_RS634,
    .model = RSCACHE_MODEL_SLOTS_RS634,
    .seq = RSCACHE_SEQ_SLOTS_RS634,
    .obj = RSCACHE_OBJ_SLOTS_RS634,
    .npc = RSCACHE_NPC_SLOTS_RS634,
    .loc = RSCACHE_LOC_SLOTS_RS634,
    .misc = RSCACHE_MISC_SLOTS_RS634,
    .cs2 = RSCACHE_CS2_SLOTS_RS634,
};
