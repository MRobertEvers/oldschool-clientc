#ifndef RSCACHE_REVISIONS_SLOTS_OBJ_H
#define RSCACHE_REVISIONS_SLOTS_OBJ_H

/*
 * Per-revision initialisers for `struct RSCache_ObjSlots`
 * (src/forms/obj/obj_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.obj` member.
 *
 * OWNED BY THE OBJ AREA AGENT. Replace a `{ 0 }` with the forms that revision
 * calls, as designated initialisers, e.g.
 *     #define RSCACHE_OBJ_SLOTS_OSRS239 { .decode_x = x_v3_decode, ... }
 * Data only: no `if`, `switch`, `for`, `while` or `?:` (make check-forms).
 *
 * Every value below is what the pre-forms derivation gave that revision's
 * profile (RSCache_Dat2ConfigObjFlags and the deleted CodecVersion, incl. the
 * codec pins the deleted rev_dat2_rs530/558/634/643/727.c set, restated in
 * test/oracle_pins.h); test_obj_forms checks each one against a
 * verbatim copy of that derivation:
 *   - OldSchool: no 237 flags before 237 (kronos, 230-236 -> v1), then one
 *     form per flag the ladder adds: 237 v2, 238 v3, 239 v4, 241+ v5;
 *   - dat1 (lc*): the dat2 entry points read and wrote flags 0 -> v1;
 *   - RS2: the pinned codec (530/558 rs2_v1, 634/void/643 rs2_v2, 727
 *     rs2_v3). The pre-forms encoder ignored the RS2 bits and wrote the
 *     OldSchool base layout, which a second slot (`obj_encode` = obj_osrs_v1)
 *     stated; each RS2 form now encodes its own layout, so the one slot both
 *     decodes and encodes (B23, bug O3).
 */

#include "../../forms/obj/obj_slots.h"

#define RSCACHE_OBJ_SLOTS_LC225 { .obj = &obj_osrs_v1, .obj_jag = &obj_jag_v1 }
#define RSCACHE_OBJ_SLOTS_LC245_2 { .obj = &obj_osrs_v1, .obj_jag = &obj_jag_v1 }
#define RSCACHE_OBJ_SLOTS_LC254 { .obj = &obj_osrs_v1, .obj_jag = &obj_jag_v1 }
#define RSCACHE_OBJ_SLOTS_LC289 { .obj = &obj_osrs_v1, .obj_jag = &obj_jag_v1 }
#define RSCACHE_OBJ_SLOTS_RS377 { .obj = &obj_osrs_v1, .obj_jag = &obj_jag_v1 }
#define RSCACHE_OBJ_SLOTS_OSRS1 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS184_KRONOS { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS184 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS230 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS222 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS223 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS224 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS225 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS226 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS227 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS228 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS229 RSCACHE_OBJ_SLOTS_OSRS230
#define RSCACHE_OBJ_SLOTS_OSRS231 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS232 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS233 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS234 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS235 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS236 { .obj = &obj_osrs_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS237 { .obj = &obj_osrs_v2, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS238 { .obj = &obj_osrs_v3, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS239 { .obj = &obj_osrs_v4, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS240 RSCACHE_OBJ_SLOTS_OSRS239
#define RSCACHE_OBJ_SLOTS_OSRS241 { .obj = &obj_osrs_v5, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS242 { .obj = &obj_osrs_v5, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS243 { .obj = &obj_osrs_v5, .obj_jag = NULL }
/* `[ids] wide` names this type (docs/PACK_REVCONFIG.md, "Wide ids on the
 * client"); src/revisions/tables/osrs243_wide.c. */
#define RSCACHE_OBJ_SLOTS_OSRS243_WIDE { .obj = &obj_osrs_wide_v3, .obj_jag = NULL }
/* With `param` in the set: 4-byte param keys (opcode 249), and what the
 * server's bodies use for every record; src/revisions/tables/osrs243_wide.c. */
#define RSCACHE_OBJ_SLOTS_OSRS243_PARAM { .obj = &obj_osrs_param_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_OSRS243_WIDE_PARAM { .obj = &obj_osrs_wide_param_v3, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_RS530 { .obj = &obj_rs2_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_RS558 { .obj = &obj_rs2_v1, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_RS634 { .obj = &obj_rs2_v2, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_RS634_VOID { .obj = &obj_rs2_v2, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_RS643 { .obj = &obj_rs2_v2, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_RS643_VOID { .obj = &obj_rs2_v2, .obj_jag = NULL }
#define RSCACHE_OBJ_SLOTS_RS727 { .obj = &obj_rs2_v3, .obj_jag = NULL }

#endif
