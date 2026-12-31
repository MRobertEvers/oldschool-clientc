#ifndef RSCACHE_REVISIONS_SLOTS_NPC_H
#define RSCACHE_REVISIONS_SLOTS_NPC_H

/*
 * Per-revision initialisers for `struct RSCache_NpcSlots`
 * (src/forms/npc/npc_slots.h), one macro per revision table in
 * src/revisions/tables/. Each table names its macro for the `.npc` member.
 *
 * OWNED BY THE NPC AREA AGENT. Data only: no `if`, `switch`, `for`, `while`
 * or `?:` (make check-forms).
 *
 * Every dat2 `.npc` below is the form RSCache_Dat2ConfigNpcFlags (incl. the
 * rs727 codec pin) selected for that revision's profile before the forms
 * migration; test_npc_forms checks each one against a verbatim copy of that
 * derivation. A dat1 revision has no dat2 npc records -- its npcs are npc.dat
 * entries, read through `.npc_jag`, and the codec registry routes a dat1
 * profile's npcs there -- so its `.npc` is NULL (N8: it used to name
 * npc_rs2_v1, a layout no dat1 cache holds, and the dat2 entry points answered
 * a dat1 profile with it instead of refusing). `.npc_jag` is the dat1
 * "npc.dat" layout, NULL on dat2 revisions.
 */

#include "../../forms/npc/npc_slots.h"

#define RSCACHE_NPC_SLOTS_LC225 { .npc = NULL, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_LC245_2 { .npc = NULL, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_LC254 { .npc = NULL, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_LC289 { .npc = NULL, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_RS377 { .npc = NULL, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_OSRS1 { .npc = &npc_osrs_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS184_KRONOS { .npc = &npc_osrs_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS184 { .npc = &npc_osrs_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS230 { .npc = &npc_osrs_v2, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS222 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS223 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS224 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS225 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS226 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS227 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS228 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS229 RSCACHE_NPC_SLOTS_OSRS230
#define RSCACHE_NPC_SLOTS_OSRS231 { .npc = &npc_osrs_v3, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS232 { .npc = &npc_osrs_v3, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS233 { .npc = &npc_osrs_v4, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS234 { .npc = &npc_osrs_v5, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS235 { .npc = &npc_osrs_v6, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS236 { .npc = &npc_osrs_v7, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS237 { .npc = &npc_osrs_v8, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS238 { .npc = &npc_osrs_v8, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS239 { .npc = &npc_osrs_v8, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS240 RSCACHE_NPC_SLOTS_OSRS239
#define RSCACHE_NPC_SLOTS_OSRS241 { .npc = &npc_osrs_v9, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS242 { .npc = &npc_osrs_v9, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS243 { .npc = &npc_osrs_v9, .npc_jag = NULL }
/* `[ids] wide` names this type (docs/PACK_REVCONFIG.md, "Wide ids on the
 * client"); src/revisions/tables/osrs243_wide.c. */
#define RSCACHE_NPC_SLOTS_OSRS243_WIDE { .npc = &npc_osrs_wide_v3, .npc_jag = NULL }
/* With `param` in the set: 4-byte param keys (opcode 249), and what the
 * server's bodies use for every record; src/revisions/tables/osrs243_wide.c. */
#define RSCACHE_NPC_SLOTS_OSRS243_PARAM { .npc = &npc_osrs_param_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS243_WIDE_PARAM { .npc = &npc_osrs_wide_param_v3, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS530 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS558 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS634 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS634_VOID { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS643 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS643_VOID { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS727 { .npc = &npc_rs2_v2, .npc_jag = NULL }

#endif
