#ifndef WORK_STEPS_H
#define WORK_STEPS_H

/*
 * WHICH OF THE WORK SLICE'S STEPS this machine needs (work_slice.h, the list), and
 * whether an area change needs the loading box. Told what each frame came to, it says how
 * long the next may be. It reads no clock, has no memory of its own and is one thread's.
 *
 * TWO THINGS ARE LEARNED, neither of which hangs on the step that is taken, so all steps
 * are judged by them at once:
 *
 *   OWN   what a frame's own work takes: the middle of the last WORK_STEPS_OWN frames that
 *         drew a world. A step is GOOD while that leaves the rule's share of it.
 *   NEAR  how much sliced work an area change has until what is near the player is there:
 *         the middle of the last WORK_STEPS_NEARS. A step is good for an area change when
 *         that also gets done in the rule's time, in what the frames have left.
 *
 * Neither is known at first, and what is not known keeps no step from being taken.
 *
 * THE STEP is the fastest good one. A slower one is taken at once. A faster one is taken
 * when it has been good with a fifth to spare for WORK_STEPS_UP frames, and for twice as
 * many each time it had to be left again soon.
 *
 * AN AREA CHANGE (WorkSteps_Change to WorkSteps_ChangeEnd) has a step of its own, never a
 * faster one: the player has nothing to look at meanwhile. After it the frames are as long
 * as before, for the far zones can wait. If it takes longer than the rule's time while the
 * work, not a read or a worker, is what it waits for, the next step is taken.
 *
 * THE BOX: no step is good for the change, or the last one took too long, and the rule
 * wants one. It stays until the caller ends the change.
 */

#include "ledger/ledger.h"
#include "ledger/work_slice.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

enum
{
    WORK_STEPS_OWN = 31,
    WORK_STEPS_NEARS = 5,
    /* The middle is taken again after so many new ones. */
    WORK_STEPS_OWN_EVERY = 8,
    WORK_STEPS_UP = 40,
    WORK_STEPS_UP_MAX = 2560,
    /* The same for area changes, counted in changes. */
    WORK_STEPS_CHANGES_UP_MAX = 16,
};

struct WorkStepsFrame
{
    /* From its start to the next one's. */
    uint32_t took_us;
    uint32_t own_us;
    uint32_t sliced_us;
    /* It drew a world: what its own work took is what a frame's does. */
    bool drew;
    /* Work that could run was left for the next frame. */
    bool left_over;
};

/* When a faster step is taken: `need` judgements in a row said so. */
struct WorkStepsUp
{
    uint32_t need;
    uint32_t good;
    /* Judgements since the last one was. */
    uint32_t since;
};

struct WorkSteps
{
    uint32_t own[WORK_STEPS_OWN];
    uint32_t own_count;
    uint32_t own_us; /* 0: not known */
    uint32_t near[WORK_STEPS_NEARS];
    uint32_t near_count;
    uint32_t near_us; /* 0: not known */

    /* A step may be one past the list's last: that one is not good either. */
    int step;
    struct WorkStepsUp up;

    /* An area change's; between two, the last one's. */
    bool changing;
    bool boxed;
    int change_step;
    struct WorkStepsUp change_up;
    /* The sliced work it has had, and how long it has waited for that at this step. */
    uint32_t change_us;
    uint32_t waited_us;
    bool near_there;
};

static inline void
WorkSteps_Init(struct WorkSteps* s)
{
    assert(s);
    *s = (struct WorkSteps){
        .up = { .need = WORK_STEPS_UP, .since = UINT32_MAX },
        .change_up = { .need = 1, .since = UINT32_MAX },
    };
}

/* The middle one of `count`, at most WORK_STEPS_OWN. */
static inline uint32_t
work_steps_middle(
    uint32_t const* values,
    uint32_t count)
{
    uint32_t sorted[WORK_STEPS_OWN];

    assert(values);
    assert(count > 0);
    assert(count <= WORK_STEPS_OWN);
    for( uint32_t i = 0; i < count; i++ )
    {
        uint32_t at = i;
        for( ; at > 0 && sorted[at - 1] > values[i]; at-- )
            sorted[at] = sorted[at - 1];
        sorted[at] = values[i];
    }
    return sorted[count / 2];
}

/* The fastest good step from `from` on, or one past the last. `near_us` of work is waited
 * for (0: none is), and both figures are taken `eighths` times an eighth. */
static inline int
work_steps_first(
    struct WorkSteps const* s,
    struct WorkSliceRule const* rule,
    int from,
    uint32_t near_us,
    uint32_t eighths)
{
    uint64_t const own = (uint64_t)s->own_us * eighths / 8u;
    uint64_t const near = (uint64_t)near_us * eighths / 8u;

    for( int step = from; step < rule->step_count; step++ )
    {
        uint32_t const length = WorkSliceRule_StepUs(rule, step);
        uint32_t const pace = ledger_pace(length);

        if( own >= pace || own * 100u > (uint64_t)pace * (uint32_t)(100 - rule->free_percent) )
            continue;
        if( near * length / (pace - own) <= (uint64_t)rule->near_ms * 1000u )
            return step;
    }
    return rule->step_count;
}

/* One judgement: the step after `step`. */
static inline int
work_steps_next(
    struct WorkSteps const* s,
    struct WorkSliceRule const* rule,
    struct WorkStepsUp* up,
    int step,
    uint32_t near_us)
{
    int const good = work_steps_first(s, rule, step, near_us, 8u);
    int const faster = work_steps_first(s, rule, 0, near_us, 10u);

    if( up->since < UINT32_MAX )
        up->since++;
    up->good = good == step && faster < step ? up->good + 1u : 0u;
    if( up->good < up->need )
        return good;
    up->good = 0u;
    up->since = 0u;
    return faster;
}

/* A slower step was needed: soon after an up, the next one waits twice as long. */
static inline void
work_steps_fell(
    struct WorkStepsUp* up,
    uint32_t least,
    uint32_t most)
{
    if( up->since >= most )
        up->need = least;
    else if( up->need < most )
        up->need *= 2u;
}

static inline void
work_steps_change_to(
    struct WorkSteps* s,
    struct WorkSliceRule const* rule,
    int step)
{
    if( step > s->change_step )
        work_steps_fell(&s->change_up, 1u, WORK_STEPS_CHANGES_UP_MAX);
    s->change_step = step;
    s->boxed = s->boxed || (step == rule->step_count && rule->loading_bar != 0);
}

/* An area change begins, and what is near the player is not there. One that takes another's
 * place goes on at its step, and with its box. */
static inline void
WorkSteps_Change(
    struct WorkSteps* s,
    struct WorkSliceRule const* rule)
{
    assert(s);
    assert(rule);
    if( !s->changing )
        work_steps_change_to(
            s, rule, work_steps_next(s, rule, &s->change_up, s->change_step, s->near_us));
    s->changing = true;
    s->near_there = false;
    s->change_us = 0u;
    s->waited_us = 0u;
}

/* What is near the player is there; `sliced_us`: this frame's, so far. */
static inline void
WorkSteps_Near(
    struct WorkSteps* s,
    uint32_t sliced_us)
{
    assert(s);
    if( !s->changing || s->near_there )
        return;
    s->near_there = true;
    s->change_us += sliced_us;
    s->near[s->near_count++ % WORK_STEPS_NEARS] = s->change_us;
    s->near_us = work_steps_middle(
        s->near, s->near_count < WORK_STEPS_NEARS ? s->near_count : WORK_STEPS_NEARS);
}

/* It is over, or is not to be. */
static inline void
WorkSteps_ChangeEnd(struct WorkSteps* s)
{
    assert(s);
    s->changing = false;
    s->boxed = false;
}

static inline bool
WorkSteps_Boxed(struct WorkSteps const* s)
{
    assert(s);
    return s->boxed;
}

/* Once a frame, before it: what the last one came to. */
static inline void
WorkSteps_Frame(
    struct WorkSteps* s,
    struct WorkSliceRule const* rule,
    struct WorkStepsFrame const* last)
{
    assert(s);
    assert(rule);
    assert(last);
    if( last->drew )
    {
        int next;

        s->own[s->own_count++ % WORK_STEPS_OWN] = last->own_us;
        if( s->own_count % WORK_STEPS_OWN_EVERY == 0u )
            s->own_us = work_steps_middle(
                s->own, s->own_count < WORK_STEPS_OWN ? s->own_count : WORK_STEPS_OWN);
        next = work_steps_next(s, rule, &s->up, s->step, 0u);
        if( next > s->step )
            work_steps_fell(&s->up, WORK_STEPS_UP, WORK_STEPS_UP_MAX);
        s->step = next;
    }
    if( !s->changing || s->near_there )
        return;
    s->change_us += last->sliced_us;
    if( !last->left_over )
        return;
    s->waited_us += last->took_us;
    if( s->waited_us <= (uint32_t)rule->near_ms * 1000u || s->change_step >= rule->step_count )
        return;
    s->waited_us = 0u;
    work_steps_change_to(s, rule, work_steps_first(s, rule, s->change_step + 1, 0u, 8u));
}

/* How long a frame with sliced work in it may be: Ledger::slice_us. */
static inline uint32_t
WorkSteps_LengthUs(
    struct WorkSteps const* s,
    struct WorkSliceRule const* rule)
{
    int step;

    assert(s);
    assert(rule);
    step = s->changing && s->change_step > s->step ? s->change_step : s->step;
    return WorkSliceRule_StepUs(rule, step < rule->step_count ? step : rule->step_count - 1);
}

#endif
