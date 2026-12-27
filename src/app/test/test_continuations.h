#ifndef TEST_CONTINUATIONS_H
#define TEST_CONTINUATIONS_H

/* The end of a turn and the landings after it, for a fixture that has no frames:
 * what app/app_continuation.h does with a ledger. */

#include "game/rs_continuation.h"

static inline void
TestContinuations_BetweenTurns(struct RS_Pending* pending)
{
    (void)RS_Pending_Ask(pending);
    while( RS_Pending_Land(pending, NULL) > 0 )
        ;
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
