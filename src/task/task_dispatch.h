#ifndef COOP_DISPATCH_H
#define COOP_DISPATCH_H

/*
 * DISPATCH: which loop runs what. Loop 0 is this thread's; the others are
 * workers, which may be given room, have it taken away, or die.
 *
 *   - What somebody waits for now runs here.
 *   - Anything else goes to the least loaded worker with room for the most its
 *     kind may hold. It waits for room that this dispatch's own tasks take,
 *     and runs here when a worker could not hold it even without them.
 *   - Here too a task waits until there is room, one always being let in.
 *   - One that makes what others may be waiting for (CoopSealedKind `feeds_tasks`)
 *     goes before the rest, here if the workers are full, and waits only for the
 *     room of its own sort: those that wait for it keep theirs until it is done.
 *
 * It keeps every input until the task's last part, so a task whose worker died
 * runs again, once, here; and so does one that a worker had not the records for
 * (CoopSealedKind `else_here`). Parts that were already passed on are not passed on
 * twice: a task gives the same parts in the same order every time.
 *
 * Uses: idmap, port, sealed, parcel, mem.
 */

#include "task/task_idmap.h"
#include "task/task_port.h"
#include "task/task_sealed.h"

#include <stddef.h>

/* Loops, loop 0 included. */
#define COOP_LOOPS_MAX 9
/* Tasks a worker is given at once: enough that it does not idle until its
 * answers are read, which is not while a frame is run and drawn, few enough that a
 * cancel is worth sending. */
#define COOP_WORKER_TASKS_MAX 40

struct CoopJob;

struct CoopJobList
{
    struct CoopJob* first;
    struct CoopJob* last;
};

struct CoopDispatchLoop
{
    struct CoopJobList jobs;
    int job_count;
    /* What its jobs may hold, together, and the most they may. */
    size_t held_bytes;
    size_t room_bytes;
    /* Of `held_bytes`, by those that feed others. */
    size_t feeding_bytes;
};

enum CoopWaits
{
    COOP_WAITS_ANY,
    COOP_WAITS_FEEDS,
    COOP_WAITS_URGENT,
    COOP_WAITS
};

struct CoopDispatch
{
    struct CoopSealedKind const* kinds;
    int kind_count;
    /* A bit for each kind that no worker may be given. */
    uint32_t here_kinds;
    struct CoopIdMap jobs;
    /* Not given to a loop yet. */
    struct CoopJobList waiting[COOP_WAITS];
    struct CoopDispatchLoop loops[COOP_LOOPS_MAX];
    /* RUN, URGENT and CANCEL, each for its `loop`. */
    struct CoopPort to_loop;
    /* PARTs. */
    struct CoopPort to_owner;
    /* Tasks given to this thread and to workers, run again here, and
     * URGENT messages sent to a worker. */
    int given_here;
    int given_worker;
    int run_again;
    int urgent_sent;
    /* Of those run again, the ones a worker had not the records for, and what the
     * last to say so lacked (CoopSealed::lacks). */
    int lacked;
    int lacked_what;
};

/* `room_here`: what tasks on this thread may hold together. */
void
CoopDispatch_Init(
    struct CoopDispatch* dispatch,
    struct CoopSealedKind const* kinds,
    int kind_count,
    size_t room_here);

/* Worker `loop` may hold `room_bytes` from now on; 0: give it nothing new. */
void
CoopDispatch_SetRoom(
    struct CoopDispatch* dispatch,
    int loop,
    size_t room_bytes);

/* A RUN, URGENT or CANCEL from an owner's desk. Takes its parcel. */
void
CoopDispatch_FromOwner(
    struct CoopDispatch* dispatch,
    struct CoopMsg msg);

/* A PART from `loop`. Takes its parcel. */
void
CoopDispatch_FromLoop(
    struct CoopDispatch* dispatch,
    int loop,
    struct CoopMsg part);

/* Give the waiting tasks to loops, as far as there is room. */
void
CoopDispatch_Assign(struct CoopDispatch* dispatch);

/* Worker `loop` died: its tasks run again here. */
void
CoopDispatch_Lost(
    struct CoopDispatch* dispatch,
    int loop);

/* Worker `loop` lives but may not be used: its tasks stop and run here. */
void
CoopDispatch_Withdraw(
    struct CoopDispatch* dispatch,
    int loop);

/* Task `id` of `owner` runs here from now on, wherever it was. */
void
CoopDispatch_BringHere(
    struct CoopDispatch* dispatch,
    int owner,
    int id);

void
CoopDispatch_Clear(struct CoopDispatch* dispatch);

#endif
