#ifndef RSCACHE_FORMS_MODEL_SLOTS_H
#define RSCACHE_FORMS_MODEL_SLOTS_H

/*
 * The model area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * model datatype, the canonical form a revision calls.
 *
 * Covers: models.
 *
 * OWNED BY THE MODEL AREA AGENT. Only that agent edits this file, its
 * src/forms/model/ directory and src/revisions/slots/slots_model.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that).
 */

struct RSCache_ModelSlots
{
    /** Placeholder so the struct is not empty before the first model form
     *  lands. Delete it in the same change that adds the first real member. */
    int _unmigrated;
};

#endif
