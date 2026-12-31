#ifndef TASK_WORLD_H
#define TASK_WORLD_H

/*
 * THE WORLD REBUILD, as two kinds of sealed task.
 *
 *   REGION  one a window: everything the game reads of it, heights, collision,
 *           what stands where (WorldBuilder_RegionPut), in one part.
 *   ZONE    one a zone of 8 x 8 tiles: what is drawn of it
 *           (WorldBuilder_ZonePut), in one part. In any order, any number at
 *           once.
 *
 * What the window is, is on the game's shelf (TaskWorldWindow, by key), and
 * both kinds' input is its key. The builder that made the region is kept
 * beside it, on the loop that made it, and a zone made there uses it. A loop
 * that has not got it makes the region first, which gives the same: a builder
 * is a function of the window and the cache. So no worker is needed for a
 * zone, only quicker, and one that dies costs a region made again.
 *
 * Uses: sealed, the library's words, the world builder.
 */

#include "task/task_sealed.h"
#include "engine/torirs_lowmem.h"
#include "library/cache_library_words.h"

#include <stdint.h>

struct TaskWorldVarbit
{
    int32_t basevar;
    int32_t startbit;
    int32_t endbit;
};

struct TaskWorldWindow
{
    /* Which cache, and the window (CACHE_LIBRARY_WINDOW). */
    struct CacheLibraryNeed need;
    /* enum WorldBuildKind. */
    int32_t kind;
    /* The low-memory rules, and the player's level. */
    struct ToriRS_LowMem lowmem;
    int32_t lowmem_level;
    int32_t loc_occluders_off;
    int32_t ground_decor_blocks_inactive;
    /* The varps its multilocs are resolved against, by slot (VarPManager): ids
     * below `varp_direct_count` their own slot, then the wide ones. */
    int32_t varp_count;
    int32_t varp_direct_count;
    int32_t varp_high_count;
    int32_t varbit_count;
    int32_t readbit[32];
    TaskOffset varps;     /* int32_t */
    TaskOffset varp_high; /* int32_t */
    TaskOffset varbits;   /* struct TaskWorldVarbit */
};

struct TaskWorldRegionIn
{
    uint64_t window;
};

struct TaskWorldZoneIn
{
    uint64_t window;
    int32_t zone;
    int32_t reserved;
};

struct TaskWorldRegionOut
{
    /* WorldRegionReader's. */
    TaskOffset bytes;
    int32_t size;
    /* The locs of the window, and what they may turn into: int32_t. The game
     * has them too before it reads the region. */
    int32_t loc_count;
    TaskOffset locs;
    /* The scene elements it takes. */
    int32_t elements;
    /* What it cost, for the timing lines. */
    int32_t units;
    int32_t rounds;
    int32_t failed;
    int32_t models;
};

struct TaskWorldZoneOut
{
    /* WorldBuilder_ZoneGet's. */
    TaskOffset bytes;
    int32_t size;
};

struct TaskWorldState
{
    /* enum in task_world.c. */
    int at;
    /* Its own until the region is complete, then the one that is kept. Of the
     * tasks that lack one, the first makes it, and the others wait. */
    struct WorldMaker* maker;
    int own;
};

enum ToriRS_TaskStep
TaskWorldRegion_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskWorldRegion_Step(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskWorldZone_Begin(struct TaskSealed* self);

enum ToriRS_TaskStep
TaskWorldZone_Step(struct TaskSealed* self);

void
TaskWorld_Free(void* state);

void
TaskWorld_Prepare(void);

/* The largest window's builder and the records it is made from. A worker held
 * 53 MB at its most with that window made twice (task_world_test memory). */
#define TASK_WORLD_REGION_BYTES ((size_t)40 * 1024 * 1024)

#define TASK_WORLD_REGION_KIND                                                                     \
    { .name = "WorldRegion",                                                                       \
      .state_bytes = sizeof(struct TaskWorldState),                                                \
      .peak_bytes = TASK_WORLD_REGION_BYTES,                                                       \
      .else_here = 1,                                                                              \
      .rounds_max = 4,                                                                             \
      .begin = TaskWorldRegion_Begin,                                                              \
      .step = TaskWorldRegion_Step,                                                                \
      .free = TaskWorld_Free,                                                                      \
      .prepare = TaskWorld_Prepare }
#define TASK_WORLD_ZONE_KIND                                                                       \
    { .name = "WorldZone",                                                                         \
      .state_bytes = sizeof(struct TaskWorldState),                                                \
      .peak_bytes = (size_t)1024 * 1024,                                                           \
      .loop_bytes = TASK_WORLD_REGION_BYTES,                                                       \
      .else_here = 1,                                                                              \
      .rounds_max = 6,                                                                             \
      .begin = TaskWorldZone_Begin,                                                                \
      .step = TaskWorldZone_Step,                                                                  \
      .free = TaskWorld_Free }

#endif
