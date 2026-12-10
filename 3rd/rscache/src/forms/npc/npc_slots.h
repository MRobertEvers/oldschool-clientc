#ifndef RSCACHE_FORMS_NPC_SLOTS_H
#define RSCACHE_FORMS_NPC_SLOTS_H

/*
 * The npc area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * npc datatype, the canonical form a revision calls.
 *
 * Covers: npc configs (dat2 and dat1).
 *
 * OWNED BY THE NPC AREA AGENT. Only that agent edits this file, its
 * src/forms/npc/ directory and src/revisions/slots/slots_npc.h. See
 * src/forms/README.md.
 *
 * A member is typed by the RECORD its form decodes, so a public entry point
 * can never hand a form the wrong struct. Every revision states every member
 * (src/revisions/slots/slots_npc.h), including for records it does not have:
 * a dat1 profile handed to the dat2 npc entry points always decoded the RS2
 * layout (npc_rs2_v1), so that is stated rather than left NULL. A public entry
 * point uses its legacy-profile bridge ONLY when `cache->rev` is NULL.
 */

#include "npc_forms.h"

struct RSCache_NpcSlots
{
    /** dat2 npc records: `struct RSCache_Dat2ConfigNpc`
     *  (npc_osrs_v1..v9, npc_rs2_v1..v2). */
    const struct RSCache_OpForm* npc;
    /** Entries of a dat1 "npc.dat": `struct RSCache_Dat1ConfigNpc`
     *  (npc_jag_v1). NULL on dat2 revisions: no dat2 entry point reads it, and
     *  the dat1 entry points take no profile (dat1 has one layout). */
    const struct RSCache_OpForm* npc_jag;
};

#endif
