#ifndef DAT2_GROUP_AWAIT_H
#define DAT2_GROUP_AWAIT_H

#include "task/asyncio.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_group_cache.h"

#include <rscache.h>

/*
 * The await side of the split-group LRU (dat2_group_cache.h).
 *
 * Every record load has the same shape -- resolve (table, group), read the
 * group, find the member. Both addressing schemes reach the same place: OSRS
 * keeps records in one config group, addressed (RSCACHE_DAT2_TABLE_CONFIGS,
 * config_kind); RS2 shards them into their own table, addressed (table, id >>
 * shift). Those are both (table, group) pairs, so one cache key covers them.
 */

/** Read `group` of `table` through the store and keep it, split, in the LRU of
 *  `bc`. It is not there after the task when the cache has none. */
struct ToriRS_Task*
CreateTask_Dat2GroupLoad(
    struct Dat2BuildCache* bc,
    int table,
    int group);

/*
 * Resolve a split group into `out_`, reading it only on a miss.
 *
 * A suspension point, so it belongs at protothread top level like any other
 * await. `out_` is left NULL when the group cannot be read, and is the LRU's:
 * it is good until the next group is put there.
 */
#define TASK_AWAIT_GROUP(self, bc_, table_, group_, out_)                                          \
    do                                                                                             \
    {                                                                                              \
        (out_) = Dat2GroupCache_Get((bc_)->group_cache, (table_), (group_));                       \
        if( !(out_) )                                                                              \
        {                                                                                          \
            TASK_AWAIT_TASK(self, CreateTask_Dat2GroupLoad((bc_), (table_), (group_)));            \
            (out_) = Dat2GroupCache_Get((bc_)->group_cache, (table_), (group_));                   \
        }                                                                                          \
    } while( 0 )

#endif
