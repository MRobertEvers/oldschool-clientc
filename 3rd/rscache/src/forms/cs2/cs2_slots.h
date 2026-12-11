#ifndef RSCACHE_FORMS_CS2_SLOTS_H
#define RSCACHE_FORMS_CS2_SLOTS_H

/*
 * The cs2 area's slots in `struct RSCache_Rev` (src/rscache_rev.h): what the
 * CS2 language layer (src/cs2/) needs to know about a revision.
 *
 * Members are const descriptors, never flags or version numbers.
 */

#include "cs2_commands_forms.h"

struct RSCache_Cs2Slots
{
    /** The command signatures that differ from the generated table
     *  (cs2_commands_v1..v3): what RSCache_CS2_CommandApplyProfile installs. */
    const struct RSCache_CS2CommandsForm* commands;
};

#endif
