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
 * Every `.npc` below is the form RSCache_Dat2ConfigNpcFlags (incl. the rs727
 * codec pin) selected for that revision's profile before the forms migration;
 * test_npc_forms checks each one against a verbatim copy of that derivation.
 * A dat1 profile is not OldSchool, so the dat2 npc entry points always decoded
 * it as RS2 (npc_rs2_v1): that is stated too rather than left NULL. `.npc_jag`
 * is the dat1 "npc.dat" layout, NULL on dat2 revisions.
 */

#include "../../forms/npc/npc_slots.h"

#define RSCACHE_NPC_SLOTS_LC225 { .npc = &npc_rs2_v1, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_LC245_2 { .npc = &npc_rs2_v1, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_LC254 { .npc = &npc_rs2_v1, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_LC289 { .npc = &npc_rs2_v1, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_RS377 { .npc = &npc_rs2_v1, .npc_jag = &npc_jag_v1 }
#define RSCACHE_NPC_SLOTS_OSRS184_KRONOS { .npc = &npc_osrs_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS184 { .npc = &npc_osrs_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS230 { .npc = &npc_osrs_v2, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS231 { .npc = &npc_osrs_v3, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS232 { .npc = &npc_osrs_v3, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS233 { .npc = &npc_osrs_v4, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS234 { .npc = &npc_osrs_v5, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS235 { .npc = &npc_osrs_v6, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS236 { .npc = &npc_osrs_v7, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS237 { .npc = &npc_osrs_v8, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS238 { .npc = &npc_osrs_v8, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS239 { .npc = &npc_osrs_v8, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS241 { .npc = &npc_osrs_v9, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS242 { .npc = &npc_osrs_v9, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_OSRS243 { .npc = &npc_osrs_v9, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS530 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS558 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS634 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS634_VOID { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS643 { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS643_VOID { .npc = &npc_rs2_v1, .npc_jag = NULL }
#define RSCACHE_NPC_SLOTS_RS727 { .npc = &npc_rs2_v2, .npc_jag = NULL }

#endif
