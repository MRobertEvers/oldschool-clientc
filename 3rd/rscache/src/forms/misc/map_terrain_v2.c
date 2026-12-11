/*
 * map_terrain_v2: tile codes and overlay ids are u16 -- OldSchool from 209
 * (rs-map-viewer's SceneBuilder gates on `oldschool && revision >= 209`). The
 * width is a lineage property, not a container one: RS2 dat2 keeps v1. See
 * map_forms.h.
 */

#include "map_forms.h"

static void
map_terrain_v2_decode(
    struct RSCache_MapTerrain* terrain,
    struct RSCache_Buffer* buffer)
{
    map_terrain_tiles_get(terrain, buffer, map_terrain_code_u16_get);
}

static void
map_terrain_v2_encode(
    const struct RSCache_MapTerrain* terrain,
    struct RSCache_Buffer* buffer)
{
    map_terrain_tiles_put(
        terrain, buffer, map_terrain_code_u16_put, RSCACHE_MAP_UNDERLAY_MAX_U16);
}

const struct RSCache_MapTerrainForm map_terrain_v2 = {
    .name = "map_terrain_v2",
    .decode = map_terrain_v2_decode,
    .encode = map_terrain_v2_encode,
    .encode_bound = MAP_TERRAIN_BOUND(2u),
};
