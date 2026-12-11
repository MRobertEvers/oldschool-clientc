/*
 * map_terrain_v1: tile codes and overlay ids are u8. dat1, every RS2 revision,
 * and OldSchool before 209 (osrs184 and its Kronos build). See map_forms.h.
 */

#include "map_forms.h"

static void
map_terrain_v1_decode(
    struct RSCache_MapTerrain* terrain,
    struct RSCache_Buffer* buffer)
{
    map_terrain_tiles_get(terrain, buffer, map_terrain_code_u8_get);
}

static void
map_terrain_v1_encode(
    const struct RSCache_MapTerrain* terrain,
    struct RSCache_Buffer* buffer)
{
    /* A u8 code holds 82..255 for an underlay. */
    map_terrain_tiles_put(terrain, buffer, map_terrain_code_u8_put, RSCACHE_MAP_UNDERLAY_MAX_U8);
}

const struct RSCache_MapTerrainForm map_terrain_v1 = {
    .name = "map_terrain_v1",
    .decode = map_terrain_v1_decode,
    .encode = map_terrain_v1_encode,
    .encode_bound = MAP_TERRAIN_BOUND(1u),
};
