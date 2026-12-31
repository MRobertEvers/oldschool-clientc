#ifndef RSCACHE_REVISIONS_SLOTS_LOC_H
#define RSCACHE_REVISIONS_SLOTS_LOC_H

/*
 * Per-revision initialisers for `struct RSCache_LocSlots`
 * (src/forms/loc/loc_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.loc` member.
 *
 * OWNED BY THE LOC AREA AGENT. Replace a `{ 0 }` with the forms that revision
 * calls, as designated initialisers, e.g.
 *     #define RSCACHE_LOC_SLOTS_OSRS239 { .decode_x = x_v3_decode, ... }
 * Data only: no `if`, `switch`, `for`, `while` or `?:` (make check-forms).
 *
 * Every value is the form whose flag word equals what
 * RSCache_Dat2ConfigLocFlags derived for that revision's profile before the
 * forms migration (game, epoch, revision, quirks and the loc codec pins the
 * RS2 profile functions then carried): dat1 -> DAT; the Kronos 184 build ->
 * KRONOS (its quirk is its own revision, osrs184_kronos); stock OldSchool 184
 * (below 220) -> the base OSRS layout; OldSchool 220..236 -> OSRS_220,
 * 237..241 adds REV237_*, 242+ adds REV242_MULTI24; the 530/558 pin ->
 * RS2|RS2_530; the 634/643 pin -> RS2|RS2_NESTED_MODELS; the 727 pin adds
 * LARGE_MODEL_IDS. test_loc_forms checks each against a verbatim copy of that
 * derivation, fed those historical pins.
 */

#include "../../forms/loc/loc_slots.h"

#define RSCACHE_LOC_SLOTS_LC225 { .loc = &loc_jag_v1 }
#define RSCACHE_LOC_SLOTS_LC245_2 { .loc = &loc_jag_v1 }
#define RSCACHE_LOC_SLOTS_LC254 { .loc = &loc_jag_v1 }
#define RSCACHE_LOC_SLOTS_LC289 { .loc = &loc_jag_v1 }
#define RSCACHE_LOC_SLOTS_RS377 { .loc = &loc_jag_v1 }
/* The launch build (OldSchool 1, cache.osrs1): 78/79 carry no retain byte
 * either -- its LocType.decode reads (u16 sound, u8 range) and (u16 min,
 * u16 max, u8 range, u8 count, count x u16). 26,210 of 26,210 locs consume
 * exactly under loc_osrs_kronos_v1, 26,061 under loc_osrs_v1
 * (test/test_osrs1.c). */
#define RSCACHE_LOC_SLOTS_OSRS1 { .loc = &loc_osrs_kronos_v1 }
#define RSCACHE_LOC_SLOTS_OSRS184_KRONOS { .loc = &loc_osrs_kronos_v1 }
/* Stock 184 has no ambient-sound retain byte on 78/79 either: the real
 * Jagex dump (OpenRS2 #109, cache.osrs184) consumes 37,445 of 37,445 locs
 * exactly under loc_osrs_kronos_v1 and 36,728 under loc_osrs_v1 (the retain
 * byte reads the next opcode; loc 68 is the first). The "Kronos" loc layout
 * is the 184 layout; no table names loc_osrs_v1 (the byte arrives somewhere
 * between 184 and 230, a revision with no table). */
#define RSCACHE_LOC_SLOTS_OSRS184 { .loc = &loc_osrs_kronos_v1 }
#define RSCACHE_LOC_SLOTS_OSRS230 { .loc = &loc_osrs_v2 }
#define RSCACHE_LOC_SLOTS_OSRS222 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS223 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS224 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS225 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS226 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS227 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS228 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS229 RSCACHE_LOC_SLOTS_OSRS230
#define RSCACHE_LOC_SLOTS_OSRS231 { .loc = &loc_osrs_v2 }
#define RSCACHE_LOC_SLOTS_OSRS232 { .loc = &loc_osrs_v2 }
#define RSCACHE_LOC_SLOTS_OSRS233 { .loc = &loc_osrs_v2 }
#define RSCACHE_LOC_SLOTS_OSRS234 { .loc = &loc_osrs_v2 }
#define RSCACHE_LOC_SLOTS_OSRS235 { .loc = &loc_osrs_v2 }
#define RSCACHE_LOC_SLOTS_OSRS236 { .loc = &loc_osrs_v2 }
#define RSCACHE_LOC_SLOTS_OSRS237 { .loc = &loc_osrs_v3 }
#define RSCACHE_LOC_SLOTS_OSRS238 { .loc = &loc_osrs_v3 }
#define RSCACHE_LOC_SLOTS_OSRS239 { .loc = &loc_osrs_v3 }
#define RSCACHE_LOC_SLOTS_OSRS240 RSCACHE_LOC_SLOTS_OSRS239
#define RSCACHE_LOC_SLOTS_OSRS241 { .loc = &loc_osrs_v3 }
#define RSCACHE_LOC_SLOTS_OSRS242 { .loc = &loc_osrs_v4 }
#define RSCACHE_LOC_SLOTS_OSRS243 { .loc = &loc_osrs_v4 }
/* `[ids] wide` names this type (docs/PACK_REVCONFIG.md, "Wide ids on the
 * client"); src/revisions/tables/osrs243_wide.c. */
#define RSCACHE_LOC_SLOTS_OSRS243_WIDE { .loc = &loc_osrs_wide_v3 }
/* With `param` in the set: 4-byte param keys (opcode 249), and what the
 * server's bodies use for every record; src/revisions/tables/osrs243_wide.c. */
#define RSCACHE_LOC_SLOTS_OSRS243_PARAM { .loc = &loc_osrs_param_v1 }
#define RSCACHE_LOC_SLOTS_OSRS243_WIDE_PARAM { .loc = &loc_osrs_wide_param_v3 }
#define RSCACHE_LOC_SLOTS_RS530 { .loc = &loc_rs2_v1 }
#define RSCACHE_LOC_SLOTS_RS558 { .loc = &loc_rs2_v1 }
#define RSCACHE_LOC_SLOTS_RS634 { .loc = &loc_rs2_v2 }
#define RSCACHE_LOC_SLOTS_RS634_VOID { .loc = &loc_rs2_v2 }
#define RSCACHE_LOC_SLOTS_RS643 { .loc = &loc_rs2_v2 }
#define RSCACHE_LOC_SLOTS_RS643_VOID { .loc = &loc_rs2_v2 }
#define RSCACHE_LOC_SLOTS_RS727 { .loc = &loc_rs2_v3 }

#endif
