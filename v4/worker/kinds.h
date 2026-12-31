#ifndef V4_WORKER_KINDS_H
#define V4_WORKER_KINDS_H

/*
 * What can be done on the background thread: the kinds of sealed task (task/task_sealed.h). Each is
 * given bytes and answers bytes, and sees nothing of the client; so it gives the same here, on the
 * game's thread, when there is no other or the other one has died.
 *
 * This module is what the two sides say to each other: the numbers of the kinds, and what each is
 * given. Who does the work is written in one table, platform/worker_kinds.c.
 *
 * v3's own kinds decode and unpack, and its loaders start them. Two are v4's, in the places of v3's
 * two for the world, for how many there are is written in v3's modules:
 *
 *   KIND_WORLD   a map's region, or one of its zones (mapmaking/). In: struct WorldKindIn.
 *   KIND_READ    groups of the cache, read from the disk for the system to keep them in memory
 *                (platform/read_kind.c): after that the game's thread reads them without waiting
 *                for the disk. In: struct ReadKindIn. No answer but its end.
 *
 * There is one thread, one channel for all kinds (v3's TASKS), and one that starts them: the
 * TaskWorkers of game/background_tasks.c. The other channel is the status page's (v3's MONITOR,
 * platform/status_report.c): while it is open the loop itself says how busy it is.
 */
#include "task/kinds/task_kinds.h"

#include <stdint.h>

#define KIND_WORLD TASK_KIND_WORLD_ZONE
#define KIND_READ TASK_KIND_WORLD_REGION

/* Of what is shelved (TaskWorkers_Shelve), for tasks to ask for. */
#define SHELF_CACHE (TASK_KEY_SHELF | 1u)                       /* struct CacheLibraryCache */
#define SHELF_WINDOW(n) (TASK_KEY_SHELF | (2u + (uint64_t)(n))) /* WorldAsk_Parcel's */

/* The region, not a zone. */
#define WORLD_KIND_REGION (-1)

struct WorldKindIn
{
    uint64_t window; /* SHELF_WINDOW */
    int32_t zone;    /* x + z * side, or WORLD_KIND_REGION */
    /* Its models' vertices are wanted too, by this one (vertex_maker.h). 0: they are not. */
    int32_t vertex_maker;
};

struct ReadKindIn
{
    int32_t table; /* enum RSCache_Dat2Table */
    int32_t first;
    int32_t count;
    int32_t zero;
};

#endif
