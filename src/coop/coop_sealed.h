#ifndef COOP_SEALED_H
#define COOP_SEALED_H

/*
 * SEALED: all that a sealed task can see. A sealed task is one function that
 * is called until it says it is done. It sees its input, its own zeroed state
 * and the bytes it asked for, and nothing else: no clock, no global, no client.
 * So it runs the same on the game thread and on any worker, and may be run
 * again from its input.
 *
 * A library of kinds includes this and nothing of the runtime.
 *
 * Uses: port (for the statuses), parcel.
 */

#include "coop/coop_port.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

enum CoopStep
{
    /* A unit of work done; call again. */
    COOP_STEP_MORE = 1,
    /* It asked for bytes (CoopSealed_Ask): call again when all are answered. */
    COOP_STEP_WAIT,
    /* Over. What is in `emit`, if anything, is the last part. */
    COOP_STEP_DONE,
    COOP_STEP_FAIL,
};

/* The most a task may ask for at once. */
#define COOP_ASKS_MAX 32

struct CoopAnswer
{
    enum CoopStatus status;
    /* Read-only. NULL unless COOP_OK. */
    struct CoopParcel const* parcel;
    /* What a task before this one made of it, or left empty for this one to
     * fill in: the same bytes make the same thing, so whether it was there
     * changes nothing but the time. */
    struct CoopKept* kept;
};

struct CoopSealed
{
    struct CoopParcel const* in;
    void* state;
    /* To the last asks, in the order asked. They stay until the task asks
     * again or ends. */
    struct CoopAnswer answers[COOP_ASKS_MAX];
    int answer_count;
    uint64_t asks[COOP_ASKS_MAX];
    int ask_count;
    /* Set by a step: one part of the result, taken when the step returns. It may
     * be an answer, held once more (CoopParcel_Hold). */
    struct CoopParcel* emit;
};

struct CoopSealedKind
{
    char const* name;
    /* Its state's bytes: zeroed at the start. */
    size_t state_bytes;
    /* The most one task holds at once: what it is admitted against. */
    size_t peak_bytes;
    /* How many times it may wait for bytes that are not here. A task that
     * goes back and forth more is a bug, not a slow day. */
    int rounds_max;
    enum CoopStep (*step)(struct CoopSealed* self);
    /* Free what the state holds, wherever the task stopped. NULL: nothing. */
    void (*drop)(void* state);
    /* Make the tables of the libraries it calls, on the thread that starts
     * the others, before any does. NULL: none. */
    void (*prepare)(void);
};

/* Ask for all that can be named now, then return COOP_STEP_WAIT. */
static inline void
CoopSealed_Ask(
    struct CoopSealed* self,
    uint64_t key)
{
    assert(self->ask_count < COOP_ASKS_MAX);
    self->asks[self->ask_count++] = key;
}

#endif
