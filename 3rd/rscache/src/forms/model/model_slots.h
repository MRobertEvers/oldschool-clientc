#ifndef RSCACHE_FORMS_MODEL_SLOTS_H
#define RSCACHE_FORMS_MODEL_SLOTS_H

/*
 * The model area's slots in `struct RSCache_Rev` (src/rscache_rev.h).
 *
 * Covers: models.
 *
 * OWNED BY THE MODEL AREA AGENT. Only that agent edits this file, its
 * src/forms/model/ directory and src/revisions/slots/slots_model.h. See
 * src/forms/README.md.
 *
 * A model's layout travels with the file (a stamp in its last two bytes), so
 * the slot is not one form but a set of them: which form each stamp decodes
 * with, what rescues a rejection, and which form the revision authors in. See
 * model_forms.h.
 */

#include "model_forms.h"

struct RSCache_ModelSlots
{
    /** Never NULL in a revision table. */
    const struct RSCache_ModelSet* models;
};

#endif
