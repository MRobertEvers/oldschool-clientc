#ifndef COOP_WORLDMAP_REGION_H
#define COOP_WORLDMAP_REGION_H

/*
 * WORLD MAP REGION: the tiles of one region of the map's surface, put together
 * from the records that say where they are: one that is the whole of it, or up
 * to 64, a zone each. Then its ground colours, a picture the cache has ready.
 */

#include "task/task_sealed.h"
#include "task/kinds/task_cache_profile.h"

#include <rscache.h>

#include <stdint.h>

struct RSCache_WorldMapGeography;

#define COOP_WORLDMAP_SOURCES_MAX 64

struct CoopWorldMapSource
{
    /* In the geography table. */
    int32_t group;
    int32_t file;
    /* 1: the file has no header, and its records follow each other in it. */
    int32_t headerless;
    /* 0: the region. 1: a zone of it. */
    int32_t kind;
    int32_t planes;
    int32_t region_x;
    int32_t region_y;
    int32_t zone_x;
    int32_t zone_y;
};

struct CoopWorldMapRegionIn
{
    struct CoopProfile profile;
    int32_t area_id;
    int32_t source_count;
    struct CoopWorldMapSource sources[COOP_WORLDMAP_SOURCES_MAX];
};

/* The part. */
struct CoopWorldMapRegionOut
{
    /* The records that decoded. */
    int32_t decoded;
    /* The groups that did not come, and the ground table's, or -1: whether the
     * cache has them is for who knows its tables. */
    int32_t missing_count;
    int32_t missing[COOP_WORLDMAP_SOURCES_MAX];
    int32_t ground_missing;
    /* The tiles that have locs, and the locs, tile after tile. */
    int32_t tile_count;
    int32_t loc_count;
    /* struct RSCache_WorldMapGeography up to its locs; struct
     * CoopWorldMapTile; struct RSCache_WorldMapDecor. */
    CoopOffset head;
    CoopOffset tiles;
    CoopOffset locs;
    uint32_t reserved;
};

struct CoopWorldMapTile
{
    uint16_t tile;
    uint8_t plane;
    uint8_t reserved;
    int32_t count;
};

struct CoopParcel*
CoopWorldMapRegion_In(
    struct RSCache const* profile,
    int area_id,
    struct CoopWorldMapSource const* sources,
    int source_count);

/* The region in `part`, the caller's: ASSET memory, its locs the library's
 * (RSCache_WorldMapGeographyFreeInplace). */
struct RSCache_WorldMapGeography*
CoopWorldMapRegion_Open(struct CoopParcel const* part);

enum ToriRS_TaskStep
CoopWorldMapRegion_Begin(struct CoopSealed* self);

enum ToriRS_TaskStep
CoopWorldMapRegion_Step(struct CoopSealed* self);

void
CoopWorldMapRegion_Free(void* state);

struct CoopWorldMapGroup;

struct CoopWorldMapRegionState
{
    /* What was asked for last: groups from `first`, or the ground. */
    int asked;
    int first;
    struct CoopWorldMapGroup* groups;
    int group_count;
    struct RSCache_WorldMapGeography* geography;
    int decoded;
    int ground_group;
};

#define COOP_WORLDMAP_REGION_KIND                                                                  \
    { .name = "world map region",                                                                  \
      .state_bytes = sizeof(struct CoopWorldMapRegionState),                                       \
      .peak_bytes = 2u * 1024u * 1024u,                                                            \
      .rounds_max = 3,                                                                             \
      .begin = CoopWorldMapRegion_Begin,                                                           \
      .step = CoopWorldMapRegion_Step,                                                             \
      .free = CoopWorldMapRegion_Free }

#endif
