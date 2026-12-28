#ifndef TASK_ORDER_H
#define TASK_ORDER_H

/*
 * THE ORDER TASKS RUN IN, written down (TASK_PROFILING builds, task_profiling.h;
 * TORIRS_TASK_ORDER=<file>): one line for each step of a task,
 *
 *     turn <tab> runner <tab> result <tab> name
 *
 * turn      the client cycle the game's logic had reached
 * runner    main | parallel | background, or wants (game/rs_pending.h), or sealed:
 *           a unit of a sealed task on this thread (coop/bridge/coop_bridge.h)
 * result    done; the wait it ended in (read | trigger | count | cycle);
 *           yield, spent or render; error. Of a row of the want table: done,
 *           wait, or dropped (it was cancelled). Of a sealed unit: more, wait,
 *           done, error, or spent (the ledger refused it)
 * name      the task's; a client script's is CS2Call:<id>, a sealed task's
 *           Sealed:<kind>
 *
 * It holds no address, no clock's reading and no number that counts tasks, so
 * two builds' files of one frame-locked session can be compared line by line
 * (tools/task_order_diff.py). A task run inline (PT_TASK_AWAITSELF) is part of
 * its parent's step.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

struct TaskOrder
{
    FILE* file;
    /* Read at each step. */
    uint64_t const* turn;
};

/** NULL: nobody asked for it. */
static inline void
TaskOrder_Step(
    struct TaskOrder const* order,
    char const* runner,
    char const* result,
    char const* name)
{
    assert(runner);
    assert(result);
    assert(name);
    /* null-sentinel: no trace */
    if( !order )
        return;
    fprintf(order->file, "%llu\t%s\t%s\t%s\n", (unsigned long long)*order->turn, runner, result,
        name[0] ? name : "(unnamed)");
}

#endif
