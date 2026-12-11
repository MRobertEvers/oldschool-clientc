#ifndef RSCACHE_FORMS_MISC_WORLDMAP_FORMS_H
#define RSCACHE_FORMS_MISC_WORLDMAP_FORMS_H

/*
 * World map compositemap files: the region and chunk blocks a map area is
 * built from, then its icons (`struct RSCache_WorldMapArea`,
 * src/datatypes/dat2_worldmap.h).
 *
 *   form                 each region / chunk record ends with
 *   worldmap_icons_v1    a group id and a file id (two BigSmarts)
 *   worldmap_icons_v2    nothing: OldSchool 238 dropped the pair
 *
 * The details archive's area records have one layout and no form.
 *
 * OWNED BY THE MISC AREA AGENT.
 */

struct RSCache_Buffer;
struct RSCache_WorldMapArea;

struct RSCache_WorldMapIconsForm
{
    const char* name;
    /** A whole compositemap file into `entry` (its regions and icons). */
    void (*decode)(
        struct RSCache_WorldMapArea* entry,
        struct RSCache_Buffer* buffer);
    /** The inverse; the caller sized `buffer` to
     *  RSCache_WorldMapAreaEncodeIconsBound. */
    void (*encode)(
        const struct RSCache_WorldMapArea* entry,
        struct RSCache_Buffer* buffer);
};

extern const struct RSCache_WorldMapIconsForm worldmap_icons_v1;
extern const struct RSCache_WorldMapIconsForm worldmap_icons_v2;

#endif
