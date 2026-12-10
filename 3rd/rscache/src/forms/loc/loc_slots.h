#ifndef RSCACHE_FORMS_LOC_SLOTS_H
#define RSCACHE_FORMS_LOC_SLOTS_H

/*
 * The loc area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * loc datatype, the canonical form a revision calls.
 *
 * Covers: loc (scenery) configs, dat1 and dat2.
 *
 * OWNED BY THE LOC AREA AGENT. Only that agent edits this file, its
 * src/forms/loc/ directory and src/revisions/slots/slots_loc.h. See
 * src/forms/README.md.
 *
 * Every revision states the member (src/revisions/slots/slots_loc.h). A public
 * entry point uses its legacy-profile bridge ONLY when `cache->rev` is NULL.
 */

#include "loc_forms.h"

struct RSCache_LocSlots
{
    /** Loc records: `struct RSCache_Dat2ConfigLoc` (loc_jag_v1,
     *  loc_osrs_v1..v4, loc_osrs_kronos_v1, loc_rs2_v1..v3). dat1 revisions
     *  name loc_jag_v1: the one loc entry point serves both containers. */
    const struct RSCache_OpForm* loc;
};

#endif
