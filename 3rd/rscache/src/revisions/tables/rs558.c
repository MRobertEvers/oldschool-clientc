/*
 * Revision table: rs558. Data only -- every slot stated, no logic
 * (make check-forms). RSCache_ProfileByName("rs558") and
 * RSCache_ProfileFromRev(&RSCACHE_REV_RS558) give a profile whose
 * `rev` points here.
 *
 * RuneScape 2, rev 558 — the 2009-12-09 source cache for the Ancient Curses
 * lane (`cache.rs558_20091209_ancientcurses`), captured six days after The
 * Temple at Senntisten shipped the curses book on 2009-12-03.
 *
 * 558 sits inside the 530 lineage for geometry:
 *
 *   530 <= 558 < 610
 *
 * so it is a framemap_v3 build that is still a frame_v1 build. Do not copy
 * rs643's frame_v2 slot. frame_v2 begins at 610; naming it here would
 * consume a leading byte which is not present and shift every transform in the
 * archive — the trap that burned the rev-530 recon (docs/archive/2026-08/SUMMONING_PORT.md).
 * This table names frame_v1, as rs530's does.
 *
 * Every slot below was measured against this cache rather than assumed, using
 * short decodes (a record whose decode stopped before its payload ended) as the
 * decode gate. Per-type, rev558 vs the rev530 cache as control:
 *
 *   type        rs558 short decodes   rs530 control
 *   spotanim              0                 0
 *   obj                   0                 0
 *   loc                   0                 0
 *   npc                   0                 0
 *   seq              *1389*                 0        <- 530 form is wrong here
 *
 * SEQUENCE is the one reading that does NOT come from 530 (the table's `seq`
 * slot is seq_rs2_v2, 727's). Sequences carry the payload-free opcodes
 * 15/16/18, which the rev-530 form (seq_rs2_v1) rejects as unknown:
 * every affected record bailed at its first opcode ("consumed 1 of 101 bytes").
 * Those flags are what seq_rs2_v2 was written to accept, and
 * under it all 12593 sequences decode to completion — 0 short decodes. That is
 * the evidence the stream is being read correctly and not merely skipped past:
 * had opcode 15 carried a payload here, stepping over it would have misaligned
 * the remainder and stranded records on unknown opcodes.
 *
 * The sequence *encoder* still reports ~11% `differ` on round-trip. That is the
 * RS2 sequence encoder's own gap, not this slot: the same encoder against its
 * home revision (rs727 on cache.rs727_preeoc) reports 51% differ and a non-zero
 * `lost-here`, where rev558 reports `lost-here` 0. Import needs decode, and
 * decode is exact.
 *
 * Known-unsupported types at this revision, none of them on the curses path
 * (which needs spotanim, seq, model, framemap, sprite, interface and synth):
 *
 *   hitsplat   1654/1654 short — fails identically on the rev530 control
 *              (1431/1431), so it is pre-existing to the RS2 branch, not 558.
 *   varc       1043/1043 short — rev530 decodes its own 632 records cleanly,
 *              so the varc stream genuinely changed between 530 and 558.
 *   healthbar   155/155  short — the rev530 cache holds no healthbar records,
 *              so there is no control and the shape is simply unmeasured.
 *
 * These are read-only concerns: nothing packs *into* a 558 cache, so an
 * unsupported decode here cannot corrupt anything. Fix them if a later lane
 * needs them; do not assume the zero-record control above was a pass.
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

const struct RSCache_Rev RSCACHE_REV_RS558 = {
    .name = "rs558",
    .game = RSCACHE_GAME_RS2,
    .epoch = RSCACHE_EPOCH_DAT2,
    .revision = 558,
    .quirks = RSCACHE_QUIRK_NONE,
    .sound = RSCACHE_SOUND_SLOTS_RS558,
    .gfx = RSCACHE_GFX_SLOTS_RS558,
    .anim = RSCACHE_ANIM_SLOTS_RS558,
    .music = RSCACHE_MUSIC_SLOTS_RS558,
    .model = RSCACHE_MODEL_SLOTS_RS558,
    .seq = RSCACHE_SEQ_SLOTS_RS558,
    .obj = RSCACHE_OBJ_SLOTS_RS558,
    .npc = RSCACHE_NPC_SLOTS_RS558,
    .loc = RSCACHE_LOC_SLOTS_RS558,
    .misc = RSCACHE_MISC_SLOTS_RS558,
    .cs2 = RSCACHE_CS2_SLOTS_RS558,
};
