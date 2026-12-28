#ifndef TASK_DISPATCH_H
#define TASK_DISPATCH_H

/*
 * DISPATCH: which loop runs what. Loop 0 is this thread's; the others are
 * workers, which may be given room, have it taken away, or die.
 *
 *   - What somebody waits for now runs here.
 *   - Anything else goes to the least loaded worker with room for the most its
 *     kind may hold. It waits for room that this dispatch's own tasks take,
 *     and runs here when a worker could not hold it even without them.
 *   - Here too a task waits until there is room, one always being let in.
 *   - One that makes what others may be waiting for (TaskSealedKind `feeds_tasks`)
 *     goes before the rest, here if the workers are full, and waits only for the
 *     room of its own sort: those that wait for it keep theirs until it is done.
 *
 * It keeps every input until the task's last part, so a task whose worker died
 * runs again, once, here; and so does one that a worker had not the records for
 * (TaskSealedKind `else_here`). Parts that were already passed on are not passed on
 * twice: a task gives the same parts in the same order every time.
 *
 * Uses: idmap, port, sealed, parcel, mem.
 */

#include "task/task_idmap.h"
#include "task/task_port.h"
#include "task/task_sealed.h"

#include <stddef.h>

/* Loops, loop 0 included. */
#define TASK_LOOPS_MAX 9
/* Tasks a worker is given at once: enough that it does not idle until its
 * answers are read, which is not while a frame is run and drawn, few enough that a
 * cancel is worth sending. */
#define TASK_WORKER_TASKS_MAX 40

struct TaskJob;

struct TaskJobList
{
    struct TaskJob* first;
    struct TaskJob* last;
};

struct TaskDispatchLoop
{
    struct TaskJobList jobs;
    int job_count;
    /* What its jobs may hold, together, and the most they may. */
    size_t held_bytes;
    size_t room_bytes;
    /* Of `held_bytes`, by those that feed others. */
    size_t feeding_bytes;
};

enum TaskWaits
{
    TASK_WAITS_ANY,
    TASK_WAITS_FEEDS,
    TASK_WAITS_URGENT,
    TASK_WAITS
};

struct TaskDispatch
{
    struct TaskSealedKind const* kinds;
    int kind_count;
    /* A bit for each kind that no worker may be given. */
    uint32_t here_kinds;
    struct TaskIdMap jobs;
    /* Not given to a loop yet. */
    struct TaskJobList waiting[TASK_WAITS];
    struct TaskDispatchLoop loops[TASK_LOOPS_MAX];
    /* RUN, URGENT and CANCEL, each for its `loop`. */
    struct TaskPort to_loop;
    /* PARTs. */
    struct TaskPort to_owner;
    /* Tasks given to this thread and to workers, run again here, and
     * URGENT messages sent to a worker. */
    int given_here;
    int given_worker;
    int run_again;
    int urgent_sent;
    /* Of those run again, the ones a worker had not the records for, and what the
     * last to say so lacked (TaskSealed::lacks). */
    int lacked;
    int lacked_what;
};

/* `room_here`: what tasks on this thread may hold together. */
void
TaskDispatch_Init(
    struct TaskDispatch* dispatch,
    struct TaskSealedKind const* kinds,
    int kind_count,
    size_t room_here);

/* Worker `loop` may hold `room_bytes` from now on; 0: give it nothing new. */
void
TaskDispatch_SetRoom(
    struct TaskDispatch* dispatch,
    int loop,
    size_t room_bytes);

/* A RUN, URGENT or CANCEL from an owner's desk. Takes its parcel. */
void
TaskDispatch_FromOwner(
    struct TaskDispatch* dispatch,
    struct TaskMsg msg);

/* A PART from `loop`. Takes its parcel. */
void
TaskDispatch_FromLoop(
    struct TaskDispatch* dispatch,
    int loop,
    struct TaskMsg part);

/* Give the waiting tasks to loops, as far as there is room. */
void
TaskDispatch_Assign(struct TaskDispatch* dispatch);

/* Worker `loop` died: its tasks run again here. */
void
TaskDispatch_Lost(
    struct TaskDispatch* dispatch,
    int loop);

/* Worker `loop` lives but may not be used: its tasks stop and run here. */
void
TaskDispatch_Withdraw(
    struct TaskDispatch* dispatch,
    int loop);

/* Task `id` of `owner` runs here from now on, wherever it was. */
void
TaskDispatch_BringHere(
    struct TaskDispatch* dispatch,
    int owner,
    int id);

void
TaskDispatch_Clear(struct TaskDispatch* dispatch);

#endif
