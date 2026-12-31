#ifndef SRC_GAME_RS_CONTINUATION_H
#define SRC_GAME_RS_CONTINUATION_H

/*
 * THE SHAPE OF A CONTINUATION: what a packet handler leaves on the landing queue
 * (game/rs_pending.h) because it waits on something that must not hold the
 * packets.
 *
 * THE NAME says so: its def's name is "<What>Continuation", and the call that
 * makes one is <Layer>_<What>Continuation (App_NpcBodyContinuation,
 * RS_LocChangeContinuation, a host hook widget_<what>_continuation), so a caller
 * can see that the call returns at once and the change lands later.
 *
 * It embeds the row as a member named `cont`, after which comes its own data,
 * copied from the packet (the resolved tile, ids, labels):
 *
 *     struct ExampleContinuation
 *     {
 *         struct RS_Continuation cont;
 *         ...its own data...
 *     };
 *
 * It is a task (asyncio.h) of the landing queue, whose step reads top to bottom:
 *
 *   1. wait for what it needs, with the words every task has: TASK_AWAIT_ASSET(row,
 *      ...) here, again for each link of a chain that is only discovered step by step;
 *      TASK_AWAIT_ASSETS, _TASKS, _TRIGGER, _CYCLE. `row` is its `cont`;
 *   2. if it was cancelled while it waited, exit: a cancel ends every wait;
 *   3. check the game still wants it (the scene serial, the target and its
 *      generation, how late it is); exit if not;
 *   4. apply, reading the asset from the cache at that moment.
 *
 * A policy (too late, failed to load, replaced) is an `if` in that body. No
 * `switch` between PT_BEGIN and PT_END. In its first turn, which is where it was made,
 * no wait ends, also for what is here (TaskRunner_RunNew); so a body that may have
 * nothing to wait for begins with TASK_AWAIT_LANDING, or it would apply there.
 *
 * It never reads itself: it has the assets table do so.
 *
 * App-free: the client's half is app/app_continuation.h. The worked example is
 * game/test/rs_continuation_test.c.
 */

#include "task/asyncio.h"
#include "engine/asset_requests.h"
#include "game/rs_pending.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/** The structure of `type` whose `cont` `task` is. */
#define RS_CONTINUATION_OF(type, task) ((type*)(void*)((char*)(task) - offsetof(type, cont)))

/** Put `cont` in `index` (RS_Pending_List) as what `def` does, and on `queue`, the
 *  landing queue. */
static inline void
RS_Continuation_Start(
    struct RS_Pending* index,
    struct ToriRS_TaskQueue* queue,
    struct RS_Continuation* cont,
    struct RS_ContinuationDef const* def,
    int kind,
    struct RS_PendingKey key,
    int view,
    uint32_t scene_serial,
    uint32_t arrived_cycle)
{
    assert(index);
    assert(cont);
    assert(def);
    assert(def->vtable.step);
    assert(def->vtable.free);
    /* So that a trace, and a reader of the call that makes one, can see that it
     * returns at once and its change lands later. */
    assert(strstr(def->name, "Continuation"));
    RS_Pending_List(index, cont, kind, key, view, scene_serial, arrived_cycle);
    cont->def = def;
    cont->task.vtable = &def->vtable;
    snprintf(cont->task.name, sizeof(cont->task.name), "%s", def->name);
    cont->task.wakes_as = (uint8_t)ToriRS_ReadyRow(def->unit);
    PT_INIT(&cont->pt);
    ToriRS_TaskQueue_Add(queue, &cont->task);
}

/** The one call a continuation's free makes, however it ended. */
static inline void
RS_Continuation_Release(
    struct RS_Pending* index,
    struct Assets* assets,
    struct RS_Continuation* cont)
{
    assert(index);
    assert(assets);
    assert(cont);
    /* What it still waits for goes on without it. */
    if( cont->join > 0 )
        Assets_Unjoin(assets, &cont->join);
    if( cont->spawned > 0 )
        Task_DropSpawned(&cont->task, &cont->spawned);
    RS_Pending_Unlist(index, cont);
}

/** TORIRS_TASKQ_STATS (a TASK_PROFILING build): its change was applied on
 * client cycle `cycle`. Nothing in a build without the switch. */
static inline void
RS_Continuation_ProfApplied(
    struct RS_Continuation* cont,
    uint32_t cycle)
{
    assert(cont);
    if( !TASK_PROFILING )
        return;
    cont->prof_applied = 1;
    cont->prof_applied_cycle = cycle;
}

/** Was it cancelled (a newer one replaced it, or its scope was cancelled)? */
static inline bool
RS_Continuation_Cancelled(struct RS_Continuation const* cont)
{
    assert(cont);
    return cont->task.cancelled != 0;
}

/** How many cycles after its packet arrived `now_cycle` is. */
static inline uint32_t
RS_Continuation_LateCycles(
    struct RS_Continuation const* cont,
    uint32_t now_cycle)
{
    assert(cont);
    return now_cycle - cont->arrived_cycle;
}

/** Did the last awaited asset arrive? (FAILED: it failed; DROPPED: its load
 *  was abandoned or replaced, or the wait was cut short by a cancel.) */
static inline bool
RS_Continuation_AssetHere(struct RS_Continuation const* cont)
{
    assert(cont);
    return !cont->task.cancelled && cont->outcome == ASSET_OUTCOME_LANDED;
}

/*
 * Must it wait for its view's scene? While `built_trigger` is primed (a rebuild
 * of the view is under way, or the view awaits its first one) or the view is
 * not `built`. `built_trigger` NULL: the view is gone, and `built` says so.
 */
static inline bool
RS_Continuation_RebuildPending(
    struct RS_Continuation const* cont,
    struct ToriRS_Trigger const* built_trigger,
    bool built)
{
    assert(cont);
    /* null-sentinel: no trigger: nothing to rebuild */
    if( !built_trigger )
    {
        assert(built);
        return false;
    }
    if( ToriRS_Trigger_Primed(built_trigger) )
        return true;
    if( !built )
    {
        char line[160];

        snprintf(line, sizeof(line), "%s waits for '%s', which nothing is going to fire", cont->def->name,
            built_trigger->name);
        ToriRS_TaskFatal(line);
    }
    return false;
}

/**
 * Wait for asset `key` in table `assets`. Afterwards RS_Continuation_AssetHere says how
 * the load ended. Usable any number of times in one body, for a chain. For many at once:
 * Assets_Await on `&row->join` for each, and TASK_AWAIT_ASSETS(row, row->join); the body
 * asks the cache what arrived. A suspension point.
 */
#define TASK_AWAIT_ASSET(row, assets, key)                                                         \
    do                                                                                             \
    {                                                                                              \
        assert((row)->join == 0);                                                                  \
        (void)Assets_AwaitOutcome((assets), (key), &(row)->join, &(row)->outcome);                 \
        TASK_AWAIT_ASSETS(row, (row)->join);                                                       \
    } while( 0 )

/* The end of the one before it, noted. */
static inline struct ToriRS_Trigger*
RS_Continuation_TurnOf(
    struct RS_Pending* index,
    struct RS_Continuation* earlier)
{
    RS_Pending_NoteTurnWait(index);
    return ToriRS_TaskEnded(&earlier->task);
}

/**
 * Wait until every row of this one's kind for its key, made before it, has
 * ended, so that they apply in the order they were made. A cancelled one does
 * not count: it will not apply. A suspension point.
 */
#define TASK_AWAIT_TURN(row, index)                                                                \
    do                                                                                             \
    {                                                                                              \
        while( !(row)->task.cancelled && RS_Pending_Earlier((index), (row)) )                      \
            TASK_AWAIT_TRIGGER(                                                                    \
                row,                                                                               \
                TORIRS_TASK_WAIT_TRIGGER,                                                          \
                RS_Continuation_TurnOf((index), RS_Pending_Earlier((index), (row))));              \
    } while( 0 )

/**
 * Wait out the rebuild of this row's view (RS_Continuation_RebuildPending; both
 * arguments are read again after each). A suspension point.
 */
#define TASK_AWAIT_REBUILD(row, built_trigger, built)                                              \
    do                                                                                             \
    {                                                                                              \
        while( !(row)->task.cancelled &&                                                           \
               RS_Continuation_RebuildPending((row), (built_trigger), (built)) )                   \
            TASK_AWAIT_TRIGGER(row, TORIRS_TASK_WAIT_TRIGGER, (built_trigger));                    \
    } while( 0 )

#endif /* SRC_GAME_RS_CONTINUATION_H */
