#ifndef RSCACHE_FORMS_OBJ_SLOTS_H
#define RSCACHE_FORMS_OBJ_SLOTS_H

/*
 * The obj area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * obj datatype, the canonical form a revision calls.
 *
 * Covers: obj (item) configs.
 *
 * OWNED BY THE OBJ AREA AGENT. Only that agent edits this file, its
 * src/forms/obj/ directory and src/revisions/slots/slots_obj.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that).
 */

struct RSCache_ObjSlots
{
    /** Placeholder so the struct is not empty before the first obj form
     *  lands. Delete it in the same change that adds the first real member. */
    int _unmigrated;
};

#endif
