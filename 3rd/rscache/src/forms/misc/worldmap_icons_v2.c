/*
 * worldmap_icons_v2: OldSchool 238 on -- compositemap records end without the
 * group/file id pair, which reads as -1. See worldmap_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "worldmap_forms.h"

#include "../../datatypes/dat2_worldmap.h"
#include "../../rsbuffer.h"

static void
worldmap_icons_v2_ids_get(
    struct RSCache_Buffer* buffer,
    struct RSCache_WorldMapRegion* out)
{
    (void)buffer;
    out->group_id = -1;
    out->file_id = -1;
}

static void
worldmap_icons_v2_ids_put(
    struct RSCache_Buffer* buffer,
    const struct RSCache_WorldMapRegion* region)
{
    (void)buffer;
    (void)region;
}

static void
worldmap_icons_v2_decode(
    struct RSCache_WorldMapArea* entry,
    struct RSCache_Buffer* buffer)
{
    worldmap_icons_get(entry, buffer, worldmap_icons_v2_ids_get);
}

static void
worldmap_icons_v2_encode(
    const struct RSCache_WorldMapArea* entry,
    struct RSCache_Buffer* buffer)
{
    worldmap_icons_put(entry, buffer, worldmap_icons_v2_ids_put);
}

const struct RSCache_WorldMapIconsForm worldmap_icons_v2 = {
    .name = "worldmap_icons_v2",
    .decode = worldmap_icons_v2_decode,
    .encode = worldmap_icons_v2_encode,
};
