#ifndef SRC_GAME_RS_CONTINUATION_H
#define SRC_GAME_RS_CONTINUATION_H

/*
 * THE SHAPE OF A CONTINUATION: what a packet handler leaves in the want table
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
 * Its step reads top to bottom:
 *
 *   1. wait for what it needs: PT_CONTINUATION_AWAIT_ASSET (again for each link
 *      of a chain that is only discovered step by step);
 *   2. if it was cancelled while it waited, exit;
 *   3. check the game still wants it (the scene serial, the target and its
 *      generation, how late it is); exit if not;
 *   4. apply, reading the asset from the cache at that moment.
 *
 * A policy (too late, failed to load, replaced) is an `if` in that body. No
 * `switch` between PT_BEGIN and PT_END. A body that may wait for nothing starts
 * with PT_CONTINUATION_AWAIT_LANDING, or it would apply where it asks.
 *
 * WHAT IT MAY WAIT ON is closed:
 *
 *   an asset            PT_CONTINUATION_AWAIT_ASSET; several at once,
 *                       PT_CONTINUATION_AWAIT_ASSETS
 *   a task it starts    PT_CONTINUATION_AWAIT_TASK
 *   its turn            PT_CONTINUATION_AWAIT_TURN: every earlier one for the key
 *   its view's rebuild  PT_CONTINUATION_AWAIT_REBUILD
 *   a client cycle      PT_CONTINUATION_AWAIT_CYCLE
 *
 * Each also ends when the row is cancelled, so step 2 follows each.
 *
 * App-free: the client's half is app/app_continuation.h. The worked example is
 * game/test/rs_continuation_test.c.
 */

#include "asyncio.h"
#include "engine/asset_requests.h"
#include "game/rs_pending.h"

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/** The structure of `type` that `row` is the `cont` of. */
#define RS_CONTINUATION_OF(type, row) ((type*)((char*)(row) - offsetof(type, cont)))

/** Put `cont` in `index` (RS_Pending_List) as what `def` does. */
static inline void
RS_Continuation_Start(
    struct RS_Pending* index,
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
    assert(def->step);
    assert(def->free);
    /* So that a trace, and a reader of the call that makes one, can see that it
     * returns at once and its change lands later. */
    assert(strstr(def->name, "Continuation"));
    RS_Pending_List(index, cont, kind, key, view, scene_serial, arrived_cycle);
    cont->def = def;
    cont->fresh = 1;
    PT_INIT(&cont->pt);
}

/* Stop counting what the row still waits for: it goes on without it. */
static inline void
RS_Continuation_DropWait(
    struct Assets* assets,
    struct RS_Continuation* cont)
{
    if( cont->join > 0 && cont->joined_queue )
        ToriRS_TaskQueue_DetachJoin(cont->joined_queue, &cont->join);
    else if( cont->join > 0 )
        Assets_Unjoin(assets, &cont->join);
    cont->joined_queue = NULL;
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
    RS_Continuation_DropWait(assets, cont);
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
    return cont->cancelled != 0;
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
    return cont->outcome == ASSET_OUTCOME_LANDED;
}

/** Is one of `cont`'s kind for its key, made before it, still to end? */
static inline bool
RS_Continuation_TurnPending(
    struct RS_Pending* index,
    struct RS_Continuation const* cont)
{
    if( !RS_Pending_EarlierPending(index, cont) )
        return false;
    RS_Pending_NoteTurnWait(index);
    return true;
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

/* Who a rebuild that is waited for is with. */
static inline enum RS_ContinuationBlock
RS_Continuation_RebuildBlock(struct ToriRS_Trigger const* built_trigger)
{
    assert(built_trigger);
    assert(built_trigger->owner);
    return built_trigger->owner->kind == TORIRS_OWNER_EXTERNAL ? RS_CONTINUATION_BLOCKED_OUTSIDE
                                                               : RS_CONTINUATION_BLOCKED_ON_WORK;
}

/* Count `task` on the row, started on `queue`. */
static inline void
RS_Continuation_CountTask(
    struct RS_Continuation* cont,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_Task* task)
{
    assert(cont);
    assert(cont->join == 0);
    /* null-sentinel: a load with nothing to do is no task */
    if( !task )
        return;
    cont->joined_queue = queue;
    (void)ToriRS_TaskQueue_AddParallelPoolSubTask(queue, task, &cont->join);
}

/* Until the header's join is 0, or a cancel. */
#define RS_CONTINUATION_WAIT_COUNT()                                                               \
    do                                                                                             \
    {                                                                                              \
        while( (self->cont.join > 0 || self->cont.asking) && !self->cont.cancelled )               \
        {                                                                                          \
            if( TASK_PROFILING && self->cont.join > 0 )                                            \
                self->cont.prof_waited = 1;                                                        \
            PT_YIELD(&self->cont.pt);                                                              \
        }                                                                                          \
    } while( 0 )

/** Go on at a landing, not where the row asks. A suspension point. */
#define PT_CONTINUATION_AWAIT_LANDING()                                                            \
    do                                                                                             \
    {                                                                                              \
        while( self->cont.asking && !self->cont.cancelled )                                        \
            PT_YIELD(&self->cont.pt);                                                              \
    } while( 0 )

/**
 * Wait for asset `key` in table `assets`, or for a cancel (the wait is then
 * dropped from the table). Afterwards RS_Continuation_AssetHere says how the
 * load ended. Usable any number of times in one body, for a chain. A suspension
 * point: hold stable ids across it, never a derived index or a pointer into the
 * cache.
 */
#define PT_CONTINUATION_AWAIT_ASSET(assets, key)                                                   \
    do                                                                                             \
    {                                                                                              \
        assert(self->cont.join == 0);                                                              \
        (void)Assets_AwaitOutcome((assets), (key), &self->cont.join, &self->cont.outcome);         \
        RS_CONTINUATION_WAIT_COUNT();                                                              \
        if( self->cont.join > 0 )                                                                  \
        {                                                                                          \
            RS_Continuation_DropWait((assets), &self->cont);                                       \
            self->cont.outcome = ASSET_OUTCOME_DROPPED;                                            \
        }                                                                                          \
    } while( 0 )

/**
 * Many at once: wait for every load the body counted on its header's join
 * (several Assets_Await on `&self->cont.join`, independent records with one
 * consumer), or for a cancel, which drops the waits. No outcome: the body asks
 * the cache what arrived. A suspension point.
 */
#define PT_CONTINUATION_AWAIT_ASSETS(assets)                                                       \
    do                                                                                             \
    {                                                                                              \
        RS_CONTINUATION_WAIT_COUNT();                                                              \
        RS_Continuation_DropWait((assets), &self->cont);                                           \
    } while( 0 )

/**
 * Wait for `task`, started on `queue`; NULL: there is nothing to do
 * (CreateTask_*Load's answer for what is resident). After a cancel it runs on to
 * its own end, counted by nothing. A suspension point.
 */
#define PT_CONTINUATION_AWAIT_TASK(assets, queue, task)                                            \
    do                                                                                             \
    {                                                                                              \
        RS_Continuation_CountTask(&self->cont, (queue), (task));                                   \
        RS_CONTINUATION_WAIT_COUNT();                                                              \
        RS_Continuation_DropWait((assets), &self->cont);                                           \
    } while( 0 )

/**
 * Wait until every row of this one's kind for its key, made before it, has
 * ended, so that they apply in the order they were made. A cancelled one does
 * not count: it will not apply. A suspension point.
 */
#define PT_CONTINUATION_AWAIT_TURN(index)                                                          \
    do                                                                                             \
    {                                                                                              \
        while( !self->cont.cancelled &&                                                            \
               (self->cont.asking || RS_Continuation_TurnPending((index), &self->cont)) )          \
        {                                                                                          \
            self->cont.blocked =                                                                   \
                self->cont.asking ? RS_CONTINUATION_NOT_BLOCKED : RS_CONTINUATION_BLOCKED_ON_WORK; \
            PT_YIELD(&self->cont.pt);                                                              \
        }                                                                                          \
    } while( 0 )

/**
 * Wait out the rebuild of this row's view (RS_Continuation_RebuildPending; both
 * arguments are read again at every landing). A suspension point.
 */
#define PT_CONTINUATION_AWAIT_REBUILD(built_trigger, built)                                        \
    do                                                                                             \
    {                                                                                              \
        while( !self->cont.cancelled &&                                                            \
               (self->cont.asking ||                                                               \
                   RS_Continuation_RebuildPending(&self->cont, (built_trigger), (built))) )        \
        {                                                                                          \
            self->cont.blocked = self->cont.asking ? RS_CONTINUATION_NOT_BLOCKED                   \
                                                   : RS_Continuation_RebuildBlock((built_trigger)); \
            PT_YIELD(&self->cont.pt);                                                              \
        }                                                                                          \
    } while( 0 )

/** Not before cycle `at` on `wait_clock`. A suspension point. */
#define PT_CONTINUATION_AWAIT_CYCLE(wait_clock, at)                                                \
    do                                                                                             \
    {                                                                                              \
        while( !self->cont.cancelled &&                                                            \
               (self->cont.asking || !ToriRS_CycleReached((wait_clock)->now, (at))) )              \
        {                                                                                          \
            self->cont.clock = (wait_clock);                                                       \
            self->cont.due = (at);                                                                 \
            self->cont.timed = 1;                                                                  \
            PT_YIELD(&self->cont.pt);                                                              \
        }                                                                                          \
    } while( 0 )

#endif /* SRC_GAME_RS_CONTINUATION_H */
