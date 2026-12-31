#ifndef TEST_CONTINUATIONS_H
#define TEST_CONTINUATIONS_H

/* The end of a turn and the landings after it, for a fixture that has no frames:
 * what app/work/app_landing_queue.c does with a ledger. */

#include "game/rs_continuation.h"
#include "task/task_runner.h"

static inline void
TestContinuations_BetweenTurns(struct TaskRunner* landing)
{
    (void)TaskRunner_RunNew(landing);
    (void)TaskRunner_Land(landing, 0);
}

/* The only one, or the newest: the row a fixture just made. */
static inline struct RS_Continuation*
TestContinuations_Newest(struct RS_Pending const* pending)
{
    struct RS_Continuation* newest = NULL;

    for( struct RS_Continuation* row = RS_Pending_Next(pending, NULL); row; row = RS_Pending_Next(pending, row) )
        newest = row;
    return newest;
}

#endif
