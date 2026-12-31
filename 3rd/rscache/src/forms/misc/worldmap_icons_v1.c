/*
 * worldmap_icons_v1: compositemap records carry their group and file ids
 * (OldSchool before 238, and every other lineage). See worldmap_forms.h.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "worldmap_forms.h"

#include "../../datatypes/dat2_worldmap.h"
#include "../../rsbuffer.h"

static void
worldmap_icons_v1_ids_get(
    struct RSCache_Buffer* buffer,
    struct RSCache_WorldMapRegion* out)
{
    out->group_id = RSCache_BufferGsmart2or4null(buffer);
    out->file_id = RSCache_BufferGsmart2or4null(buffer);
}

static void
worldmap_icons_v1_ids_put(
    struct RSCache_Buffer* buffer,
    const struct RSCache_WorldMapRegion* region)
{
    RSCache_BufferPsmart2or4null(buffer, region->group_id);
    RSCache_BufferPsmart2or4null(buffer, region->file_id);
}

static void
worldmap_icons_v1_decode(
    struct RSCache_WorldMapArea* entry,
    struct RSCache_Buffer* buffer)
{
    worldmap_icons_get(entry, buffer, worldmap_icons_v1_ids_get);
}

static void
worldmap_icons_v1_encode(
    const struct RSCache_WorldMapArea* entry,
    struct RSCache_Buffer* buffer)
{
    worldmap_icons_put(entry, buffer, worldmap_icons_v1_ids_put);
}

const struct RSCache_WorldMapIconsForm worldmap_icons_v1 = {
    .name = "worldmap_icons_v1",
    .decode = worldmap_icons_v1_decode,
    .encode = worldmap_icons_v1_encode,
};
