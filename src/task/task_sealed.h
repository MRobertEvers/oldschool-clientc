#ifndef COOP_SEALED_H
#define COOP_SEALED_H

/*
 * SEALED: all that a sealed task can see. A sealed task is begun once and then
 * stepped until it says it is done. It sees its input, its own zeroed state,
 * the bytes it asked for and the records it needs, and nothing else: no clock,
 * no global, no client. So it runs the same on the game thread and on any
 * worker, and may be run again from its input.
 *
 * A library of kinds includes this and nothing of the runtime.
 *
 * A step (task/task_step.h) says MORE after a unit of work; WAIT when it asked for
 * bytes (CoopSealed_Ask), for records (`need`), or for what another task makes
 * (CoopSealed_WaitForKept); and DONE when it is over, what is in `emit`, if anything,
 * being the last part. One that did not do what it was for says so as it ends
 * (CoopSealed_Fail, CoopSealed_Lacks).
 *
 * Uses: port (for the statuses), parcel, task_step.
 */

#include "task/task_port.h"
#include "task/task_step.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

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
    /* Another task, further on than this one, is making it. */
    int making;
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
    /*
     * RECORDS: what the cache holds, decoded, too many to ask for one by one.
     * Each loop has a LIBRARY of them, and a task says in one parcel what it
     * needs (`need`, taken; its words are the library's). When it is called
     * again they are in `library`, and stay until it ends, with what it needed
     * before; `have` is what the library answers besides, this time. A record
     * that cannot be had is not there.
     */
    struct CoopParcel* need;
    struct CoopParcel const* have;
    void* library;
    /* How it ended: COOP_OK, it did what it was for. */
    enum CoopStatus ended;
    /* It waits for what another task keeps with its first answer. */
    int waits_for_kept;
    /* With COOP_NOT_RESIDENT: what is lacking, a number of the library's words, for
     * whoever counts them; 0: another task said. */
    int lacks;
    /* Set by a step that begins to make what is kept with the first answer, for
     * what is too dear to be made twice at once: over when that is there. */
    int making;
    /* Set by a step: one part of the result, taken when the step returns. It may
     * be an answer, held once more (CoopParcel_Hold). */
    struct CoopParcel* emit;
    /* How much the next step is to do, of a kind whose steps can be cut
     * (CoopSealedKind::work_most): what the one that steps it has time for. */
    uint64_t work;
    /* How much is left, for a kind of which the one with the least goes first
     * (`small_first`), and whose last step asks for no more. 0: not known. */
    uint64_t left;
    /* 1: what it emits goes to another thread, so nothing in it is lent. */
    int away;
};

struct CoopSealedKind
{
    char const* name;
    /* Its state's bytes: zeroed at the start. */
    size_t state_bytes;
    /* The most one task holds at once: what it is admitted against. */
    size_t peak_bytes;
    /* More than that, if it uses what a loop keeps between tasks and might
     * have to make it again: a worker with less room is given none. */
    size_t loop_bytes;
    /* A worker's library may lack what this thread's has: a task that ends
     * COOP_NOT_RESIDENT on a worker is run again, once, on this thread, and
     * whoever started it hears nothing of it. */
    int else_here;
    /* How many times it may wait for bytes that are not here. A task that
     * goes back and forth more is a bug, not a slow day. */
    int rounds_max;
    /* A step does about as much work as it is told, in about nanoseconds of an
     * Apple M4: between these. 0: its steps are what they are. */
    uint64_t work_least;
    uint64_t work_most;
    /* Of several that nobody waits for now, the one with the least left goes first,
     * so that a small one does not wait for a large one; and every other time the
     * oldest, so that small ones, however many come, do not keep a large one from
     * its end. */
    int small_first;
    /* Tasks that have their room may be waiting for what it makes: it is never kept
     * out for the room that they hold. */
    int feeds_tasks;
    /* Once, where it runs: its state made, its first asks. A unit of work like
     * any other. */
    enum ToriRS_TaskStep (*begin)(struct CoopSealed* self);
    /* From then on. NULL: `begin` ends it. */
    enum ToriRS_TaskStep (*step)(struct CoopSealed* self);
    /* Free what the state holds, wherever the task stopped. NULL: nothing. */
    void (*free)(void* state);
    /* Make the tables of the libraries it calls, on the thread that starts
     * the others, before any does. NULL: none. */
    void (*prepare)(void);
};

/* Over, and it failed. */
static inline enum ToriRS_TaskStep
CoopSealed_Fail(struct CoopSealed* self)
{
    self->ended = COOP_FAILED;
    return TORIRS_STEP_DONE;
}

/* Over: what it needs is not where this loop looks. */
static inline enum ToriRS_TaskStep
CoopSealed_Lacks(struct CoopSealed* self)
{
    self->ended = COOP_NOT_RESIDENT;
    return TORIRS_STEP_DONE;
}

/* Another task makes what this one wants kept with its first answer (struct
 * CoopAnswer `making`): it goes on when that is there, or when that task ended
 * without it. */
static inline enum ToriRS_TaskStep
CoopSealed_WaitForKept(struct CoopSealed* self)
{
    self->waits_for_kept = 1;
    return TORIRS_STEP_WAIT;
}

/* Ask for all that can be named now, then return TORIRS_STEP_WAIT. */
static inline void
CoopSealed_Ask(
    struct CoopSealed* self,
    uint64_t key)
{
    assert(self->ask_count < COOP_ASKS_MAX);
    self->asks[self->ask_count++] = key;
}

#endif
