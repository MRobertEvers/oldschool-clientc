#ifndef SRC_ENGINE_ASSET_LOAD_TASK_H
#define SRC_ENGINE_ASSET_LOAD_TASK_H

/*
 * The task a loader of the assets table queues (on the queue the table
 * chooses, CacheProvider_AssetLoadQueue: today the parallel queue): it runs
 * the cache's own load task (the child) to its end and reports the end to the
 * table, landed when `resident` says the asset is here.
 *
 * For a loader's `start` (engine/asset_requests.h):
 *
 *     struct AssetLoadTask* task = AssetLoadTask_New(assets, key, resident, data);
 *     return AssetLoadTask_Start(task, CreateTask_SoundLoad(provider, key.id),
 *         CacheProvider_AssetLoadQueue(provider));
 *
 * `args` is storage the child may read by pointer for as long as it runs (an
 * obj model load reads its obj and count arrays that way). A task freed
 * before its child ended reports itself abandoned. (Its `land_mask`, kinds
 * whose callback waiters landed at a load's end, went with the last of those
 * waiters: whoever waits now is a task joined on the table.)
 */

#include "asyncio.h"
#include "engine/asset_requests.h"

struct AssetLoadTask
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Assets* assets;
    struct AssetKey key;
    bool (*resident)(
        void* data,
        struct AssetKey key);
    void* data;
    /* Handed to the await on the first run. */
    struct ToriRS_Task* child;
    int args[2];
    /* The end has been reported. */
    int ended;
};

/** `task` as an AssetLoadTask, or NULL when it is some other task. */
struct AssetLoadTask const*
AssetLoadTask_Of(struct ToriRS_Task const* task);

struct AssetLoadTask*
AssetLoadTask_New(
    struct Assets* assets,
    struct AssetKey key,
    bool (*resident)(
        void* data,
        struct AssetKey key),
    void* data);

/**
 * Queue `task` on `queue` (CacheProvider_AssetLoadQueue's answer) to run
 * `child`. A NULL child (the cache makes no
 * task for a record it holds) frees `task` and answers HERE when `resident`
 * says so, FAILED otherwise.
 */
enum AssetStart
AssetLoadTask_Start(
    struct AssetLoadTask* task,
    struct ToriRS_Task* child,
    struct ToriRS_TaskQueue* queue);

/*
 * NEEDED NOW: what a parked task waits on, followed down the whole chain --
 * a count, the tasks counted on it (on `parallel` or `deferred`), the assets
 * table's loads it is joined on (their AssetLoadTask on `parallel`), what
 * each of those is parked on in turn, a trigger's owner -- collecting the
 * DETACHED tasks (on `deferred`) the chain reaches: a loader's heavy half it
 * spawned there and joined (the world map's decode). A main-queue task that
 * waits on those must not sit behind the deferred queue's slice: its owner
 * finishes them in place (App_TaskNeededNowFinish).
 */
#define ASSET_NEEDED_NOW_MAX 32
#define ASSET_NEEDED_NOW_DEPTH 8

struct AssetNeededNow
{
    struct ToriRS_TaskQueue const* parallel;
    struct ToriRS_TaskQueue const* deferred;
    struct Assets const* assets;
    /* The detached tasks the chain reaches (the trees under them count). */
    struct ToriRS_Task const* roots[ASSET_NEEDED_NOW_MAX];
    int count;
    int depth;
    /* AssetNeededNow_ForEachRead's: called with every queued task the chain
     * reaches whose read is out (io.pending), and whether the walk stopped
     * at its depth bound with a chain still going. */
    void (*read)(
        void* ud,
        struct ToriRS_Task* task);
    void* read_ud;
    int truncated;
};

/** Collect what `waiter` (a queued, parked task) needs now; returns the
 *  number of detached roots found. */
int
AssetNeededNow_Collect(
    struct AssetNeededNow* nn,
    struct ToriRS_Task const* waiter,
    struct ToriRS_TaskQueue const* parallel,
    struct ToriRS_TaskQueue const* deferred,
    struct Assets const* assets);

/*
 * Does `waiter` (a queued task, parked or not) wait on `target` now? Followed
 * down the same chain as AssetNeededNow_Collect: a count and the tasks
 * counted on it (on `parallel` or `deferred`), a trigger's owner, and the
 * table's keys joined on a count -- `target` itself when it is the load
 * (AssetLoadTask) of one of those keys. A load reached only through another
 * load's own wait is not followed. What is asked before a group is
 * unpacked off the game thread, or in slices (App_TaskNeededNow).
 */
int
AssetNeededNow_Reaches(
    struct ToriRS_Task const* waiter,
    struct ToriRS_Task const* target,
    struct ToriRS_TaskQueue const* parallel,
    struct ToriRS_TaskQueue const* deferred,
    struct Assets const* assets);

/**
 * The same walk from `waiter`, calling `read` with every queued task it
 * reaches whose READ is out (its item pending), or that waits for sealed work, as
 * the store's reads do while a group is unpacked: what a parked main head
 * is waiting on, which the main queue's drain has done at once when it was put off
 * (Platform_IO_Expedite, CoopBridge_Hurry). Returns 1 when
 * the walk was cut at its depth bound with a chain still going (it may have
 * missed one).
 */
int
AssetNeededNow_ForEachRead(
    struct ToriRS_Task const* waiter,
    struct ToriRS_TaskQueue const* parallel,
    struct ToriRS_TaskQueue const* deferred,
    struct Assets const* assets,
    void (*read)(
        void* ud,
        struct ToriRS_Task* task),
    void* ud);

/** Is `task` a root of `ud` (struct AssetNeededNow) or under one (its
 *  join_parent / inline_parent links)? A TaskRunner_RunTree filter. */
int
AssetNeededNow_Has(
    void* ud,
    struct ToriRS_Task const* task);

#endif /* SRC_ENGINE_ASSET_LOAD_TASK_H */
