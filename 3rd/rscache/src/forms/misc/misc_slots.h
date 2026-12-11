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

#include "map_forms.h"

struct RSCache_MiscSlots
{
    /** Map square terrain tile stream (map_terrain_v1 u8, v2 u16). Stated
     *  for every revision, dat1 included: a dat1 profile handed to the dat2
     *  map entry points decoded u8. */
    const struct RSCache_MapTerrainForm* map_terrain;
    /** How a square's loc archive is stored (map_locs_plain_v1,
     *  map_locs_xtea_v1): the answer RSCache_MapLocsEncrypted gives. */
    const struct RSCache_MapLocsForm* map_locs;
};

#endif
