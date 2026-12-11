/*
 * Revision table: rs727. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("rs727") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_RS727) give a profile whose
 * `rev` points here.
 *
 * RuneScape 2, rev 727 — the last pre-EoC branch (`cache.rs727_preeoc`).
 *
 * game=rs2 epoch=dat2 revision=727. It shares the 643 branch's container and
 * geometry layout, so those slots name 643's forms; what moved is the npc and
 * obj *config* streams (npc_rs2_v2, obj_rs2_v3), and loc (loc_rs2_v3) and bas
 * (bas_rs2_v2) with them.
 *
 * ## What changed since 643, and how it was settled
 *
 * The opcode tables come from rsmv (`~/Documents/git_repos/rsmv/src/opcodes/`),
 * which states every RS2/RS3 config opcode with `buildnr` gates. The gates that
 * bite at 727:
 *
 *   - npc opcodes 0x01 / 0x3C hold **varuint** model ids from build 669, and
 *     every obj model field does from build 670. A varuint is two bytes when the
 *     top bit of the first is clear and four when it is set, so under the 643
 *     u16 reading a model list is the right length only by accident and every
 *     field after it lands wrong.
 *   - obj opcodes 0x17 / 0x19 dropped their trailing type byte at build 502.
 *   - npc 0x6A / 0x76 and obj 0x2A / 0x2B carry different structures than the
 *     643 opcodes sharing those numbers, and about thirty opcodes per type have
 *     no 643 counterpart at all.
 *
 * Same opcode number, different structure — so each type gets a form of its
 * own rather than a flag widening 643's.
 *
 * ## What the slots are checked against
 *
 * A config record ends with opcode 0 at exactly its file length, so a wrong
 * payload width anywhere makes a record miss its terminator. Over
 * `cache.rs727_preeoc`: **24,803 of 24,803** obj records and **15,632 of
 * 15,661** npc records consume exactly. The 29 that do not are one npc family
 * (ids 8729-9065) using opcodes 0xCC-0xDF that no available reference
 * documents; they stop at that opcode with `_consumed` short, which is the
 * signal every caller already checks. See EXCEPTIONS.md B23.
 *
 * The npc and obj forms write what they read, proven by round trip only
 * (EXCEPTIONS.md B23): no 727 cache has been written and read back by a
 * client.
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

const struct RSCache_Rev RSCACHE_REV_RS727 = {
    .name = "rs727",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 727,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS727,
    .gfx = RSCACHE_GFX_SLOTS_RS727,
    .anim = RSCACHE_ANIM_SLOTS_RS727,
    .music = RSCACHE_MUSIC_SLOTS_RS727,
    .model = RSCACHE_MODEL_SLOTS_RS727,
    .seq = RSCACHE_SEQ_SLOTS_RS727,
    .obj = RSCACHE_OBJ_SLOTS_RS727,
    .npc = RSCACHE_NPC_SLOTS_RS727,
    .loc = RSCACHE_LOC_SLOTS_RS727,
    .misc = RSCACHE_MISC_SLOTS_RS727,
    .cs2 = RSCACHE_CS2_SLOTS_RS727,
};
