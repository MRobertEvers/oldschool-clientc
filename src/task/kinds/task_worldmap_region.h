#ifndef TASK_WORLDMAP_REGION_H
#define TASK_WORLDMAP_REGION_H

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

#define TASK_WORLDMAP_SOURCES_MAX 64

struct TaskWorldMapSource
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

struct TaskWorldMapRegionIn
{
    struct TaskCacheProfile profile;
    int32_t area_id;
    int32_t source_count;
    struct TaskWorldMapSource sources[TASK_WORLDMAP_SOURCES_MAX];
};

/* The part. */
struct TaskWorldMapRegionOut
{
    /* The records that decoded. */
    int32_t decoded;
    /* The groups that did not come, and the ground table's, or -1: whether the
     * cache has them is for who knows its tables. */
    int32_t missing_count;
    int32_t missing[TASK_WORLDMAP_SOURCES_MAX];
    int32_t ground_missing;
    /* The tiles that have locs, and the locs, tile after tile. */
    int32_t tile_count;
    int32_t loc_count;
    /* struct RSCache_WorldMapGeography up to its locs; struct
     * TaskWorldMapTile; struct RSCache_WorldMapDecor. */
    TaskOffset head;
    TaskOffset tiles;
    TaskOffset locs;
    uint32_t reserved;
};

struct TaskWorldMapTile
{
    uint16_t tile;
    uint8_t plane;
    uint8_t reserved;
    int32_t count;
};

struct TaskParcel*
TaskWorldMapRegion_In(
    struct RSCache const* profile,
    int area_id,
    struct TaskWorldMapSource const* sources,
    int source_count);

/* The region in `part`, the caller's: ASSET memory, its locs the library's
 * (RSCache_WorldMapGeographyFreeInplace). */
struct RSCache_WorldMapGeography*
TaskWorldMapRegion_Open(struct TaskParcel const* part);

enum ToriRS_TaskStep
TaskWorldMapRegion_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskWorldMapRegion_Step(struct TaskSealed* self);

void
TaskWorldMapRegion_Free(void* state);

struct TaskWorldMapGroup;

struct TaskWorldMapRegionState
{
    /* What was asked for last: groups from `first`, or the ground. */
    int asked;
    int first;
    struct TaskWorldMapGroup* groups;
    int group_count;
    struct RSCache_WorldMapGeography* geography;
    int decoded;
    int ground_group;
};

#define TASK_WORLDMAP_REGION_KIND                                                                  \
    { .name = "world map region",                                                                  \
      .state_bytes = sizeof(struct TaskWorldMapRegionState),                                       \
      .peak_bytes = 2u * 1024u * 1024u,                                                            \
      .rounds_max = 3,                                                                             \
      .begin = TaskWorldMapRegion_Begin,                                                           \
      .step = TaskWorldMapRegion_Step,                                                             \
      .free = TaskWorldMapRegion_Free }

#endif
