#ifndef RSCACHE_REVISIONS_SLOTS_SEQ_H
#define RSCACHE_REVISIONS_SLOTS_SEQ_H

/*
 * Per-revision initialisers for `struct RSCache_SeqSlots`
 * (src/forms/seq/seq_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.seq` member.
 *
 * OWNED BY THE SEQ AREA AGENT. Replace a `{ 0 }` with the forms that revision
 * calls, as designated initialisers, e.g.
 *     #define RSCACHE_SEQ_SLOTS_OSRS239 { .decode_x = x_v3_decode, ... }
 * Data only: no `if`, `switch`, `for`, `while` or `?:` (make check-forms).
 * Every value below is what the (deleted) sequence / bas codec-version
 * derivation selected for that revision's profile before the forms migration
 * (incl. the codec pins the deleted rev_*.c profile functions then set,
 * test/oracle_pins.h); test_seq_forms checks each one against a verbatim copy
 * of that derivation. That includes the answers for
 * records a revision does not have: a dat1 profile handed to the dat2 sequence
 * entry points decoded seq_osrs_v3, and every non-727 profile handed to the bas
 * entry points decoded bas_rs2_v1, so those are stated too rather than left
 * NULL (which would change what those calls do).
 */

#include "../../forms/seq/seq_slots.h"

#define RSCACHE_SEQ_SLOTS_LC225 { .seq = &seq_osrs_v3, .seq_jag = &seq_jag_v1, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_LC245_2 { .seq = &seq_osrs_v3, .seq_jag = &seq_jag_v1, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_LC254 { .seq = &seq_osrs_v3, .seq_jag = &seq_jag_v1, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_LC289 { .seq = &seq_osrs_v3, .seq_jag = &seq_jag_v1, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS377 { .seq = &seq_osrs_v3, .seq_jag = &seq_jag_v1, .bas = &bas_rs2_v1 }
/* The launch build: opcode 13 is a count then a u24 per frame sound (V1). */
#define RSCACHE_SEQ_SLOTS_OSRS1 { .seq = &seq_osrs_v1, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS184_KRONOS { .seq = &seq_osrs_v1, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS184 { .seq = &seq_osrs_v1, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS230 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
/* 222..225: the frame-sound records split (220), no weight byte yet (226). */
#define RSCACHE_SEQ_SLOTS_OSRS222 { .seq = &seq_osrs_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS223 { .seq = &seq_osrs_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS224 { .seq = &seq_osrs_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS225 { .seq = &seq_osrs_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS226 RSCACHE_SEQ_SLOTS_OSRS230
#define RSCACHE_SEQ_SLOTS_OSRS227 RSCACHE_SEQ_SLOTS_OSRS230
#define RSCACHE_SEQ_SLOTS_OSRS228 RSCACHE_SEQ_SLOTS_OSRS230
#define RSCACHE_SEQ_SLOTS_OSRS229 RSCACHE_SEQ_SLOTS_OSRS230
#define RSCACHE_SEQ_SLOTS_OSRS231 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS232 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS233 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS234 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS235 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS236 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS237 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS238 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS239 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS240 RSCACHE_SEQ_SLOTS_OSRS239
#define RSCACHE_SEQ_SLOTS_OSRS241 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS242 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_OSRS243 { .seq = &seq_osrs_v3, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS530 { .seq = &seq_rs2_v1, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS558 { .seq = &seq_rs2_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS634 { .seq = &seq_rs2_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS634_VOID { .seq = &seq_rs2_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS643 { .seq = &seq_rs2_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS643_VOID { .seq = &seq_rs2_v2, .seq_jag = NULL, .bas = &bas_rs2_v1 }
#define RSCACHE_SEQ_SLOTS_RS727 { .seq = &seq_rs2_v2, .seq_jag = NULL, .bas = &bas_rs2_v2 }

#endif
