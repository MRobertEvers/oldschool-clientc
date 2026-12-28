#ifndef WORK_SLICE_H
#define WORK_SLICE_H

/*
 * HOW LONG A FRAME MAY BE WHILE THERE IS SLICED WORK: the revision's `[frame]`
 * work_slice_* keys (revconfig/README.md), their defaults, and how they are read.
 *
 * A client may draw faster than it can build a world, so while work can run a frame is
 * as long as one of STEP_FPS, the first unless the machine is too slow for it
 * (Ledger::slice_us). Depends on libc alone and keeps nothing.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum
{
    WORK_SLICE_STEPS_MAX = 8,
    WORK_SLICE_FPS_MAX = 1000,
};

struct WorkSliceRule
{
    /* work_slice_fps=: frames a second at each step, fastest first. */
    int step_fps[WORK_SLICE_STEPS_MAX];
    int step_count;
    /* work_slice_loading_bar=: after the last step, 1: the loading box, and the rest at
     * once; 0: it goes on at that step. */
    int loading_bar;
    /* work_slice_free_percent=: what the frame's own work must leave of a step's. */
    int free_percent;
    /* work_slice_near_ms=: how long what is near the player may take at a step. */
    int near_ms;
};

static inline struct WorkSliceRule
WorkSliceRule_Default(void)
{
    return (struct WorkSliceRule){
        .step_fps = { 50, 30, 12 },
        .step_count = 3,
        .loading_bar = 1,
        .free_percent = 25,
        .near_ms = 1000,
    };
}

/* "50,30,12" into `rule`; false, and `rule` as it was: no list of 1 to
 * WORK_SLICE_STEPS_MAX rates of 1 to WORK_SLICE_FPS_MAX, each less than the one before. */
static inline bool
WorkSliceRule_ReadSteps(
    struct WorkSliceRule* rule,
    char const* text)
{
    int fps[WORK_SLICE_STEPS_MAX] = { 0 };
    int count = 0;

    assert(rule);
    assert(text);
    for( ;; )
    {
        char* end;
        long const n = strtol(text, &end, 10);

        if( end == text || n < 1 || n > WORK_SLICE_FPS_MAX || count == WORK_SLICE_STEPS_MAX ||
            (count > 0 && n >= fps[count - 1]) )
            return false;
        fps[count++] = (int)n;
        end += strspn(end, " \t");
        if( *end == '\0' )
            break;
        if( *end != ',' )
            return false;
        text = end + 1;
    }
    memcpy(rule->step_fps, fps, sizeof(fps));
    rule->step_count = count;
    return true;
}

static inline uint32_t
WorkSliceRule_StepUs(
    struct WorkSliceRule const* rule,
    int step)
{
    assert(rule);
    assert(step >= 0);
    assert(step < rule->step_count);
    return 1000000u / (uint32_t)rule->step_fps[step];
}

#endif
