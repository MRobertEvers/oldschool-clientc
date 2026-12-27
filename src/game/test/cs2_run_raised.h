#ifndef SRC_GAME_TEST_CS2_RUN_RAISED_H
#define SRC_GAME_TEST_CS2_RUN_RAISED_H

/* The main queue's part in a raised script's turn, for a test that has no App:
 * run, in order, everything raised before task `before`, what those raise
 * included. Returns how many ran. */

#include "game/cs2_call.h"

static inline int
Cs2_TestRunRaised(
    struct RS_CS2Host* host,
    uint64_t before)
{
    int ran = 0;

    while( RS_CS2_RunNextRaised(host, before) )
        ran++;
    return ran;
}

#endif
