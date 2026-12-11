#ifndef RSCACHE_FORMS_OBJ_SLOTS_H
#define RSCACHE_FORMS_OBJ_SLOTS_H

/*
 * The obj area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * obj datatype, the canonical form a revision calls.
 *
 * Covers: obj (item) configs, dat2 and dat1.
 *
 * OWNED BY THE OBJ AREA AGENT. Only that agent edits this file, its
 * src/forms/obj/ directory and src/revisions/slots/slots_obj.h. See
 * src/forms/README.md.
 *
 * A member is typed by the RECORD its form handles, so a public entry point
 * can never hand a form the wrong struct. Every revision states every member
 * (src/revisions/slots/slots_obj.h), including for records it does not have:
 * a dat1 profile handed to the dat2 obj entry points always read and wrote the
 * OldSchool base layout, so its `obj` / `obj_encode` say obj_osrs_v1. A public
 * entry point uses its legacy-profile bridge ONLY when `cache->rev` is NULL.
 */

#include "obj_forms.h"

struct RSCache_ObjSlots
{
    /** What a dat2 obj record of this revision is DECODED with:
     *  `struct RSCache_Dat2ConfigObj` (obj_osrs_v1..v5, obj_rs2_v1..v3). */
    const struct RSCache_OpForm* obj;
    /**
     * What `RSCache_Dat2ConfigObjEncodeProfile` WRITES for this revision. The
     * same form as `obj` everywhere but RS2: no RS2 obj encoder exists, and the
     * pre-forms encoder wrote the OldSchool base layout (obj_osrs_v1) whatever
     * the profile said (EXCEPTIONS.md B23). Stated, not derived, so that an RS2
     * encoder later is a one-line change per table.
     */
    const struct RSCache_OpForm* obj_encode;
    /** Entries of a dat1 "obj.dat": `struct RSCache_Dat1ConfigObj`
     *  (obj_jag_v1). NULL on dat2 revisions: no dat2 entry point reads it, and
     *  the dat1 entry points take no profile (dat1 has one layout). */
    const struct RSCache_OpForm* obj_jag;
};

#endif
