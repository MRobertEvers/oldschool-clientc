#ifndef RSCACHE_FORMS_MISC_SLOTS_H
#define RSCACHE_FORMS_MISC_SLOTS_H

/*
 * The misc area's slots in `struct RSCache_Rev` (src/rscache_rev.h): for each
 * misc datatype, the canonical form a revision calls.
 *
 * Covers: everything else: sprites, fonts, textures, frames, framemaps, animaya, skeletal bases, components, maps/mapsquares, spotanim, flo, idk, enum/struct/param/db/var/inv, healthbar/hitsplat, mapelement, worldmap, soundscape, defaults, clientscript.
 *
 * OWNED BY THE MISC AREA AGENT. Only that agent edits this file, its
 * src/forms/misc/ directory and src/revisions/slots/slots_misc.h. See
 * src/forms/README.md.
 *
 * Members are function pointers to forms (or small const descriptors), never
 * flags or version numbers for a codec to branch on. A revision with no form
 * for a member leaves it NULL (the `{ 0 }` initialiser does that).
 */

struct RSCache_MiscSlots
{
    /** Placeholder so the struct is not empty before the first misc form
     *  lands. Delete it in the same change that adds the first real member. */
    int _unmigrated;
};

#endif
