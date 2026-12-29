#ifndef TASK_HUB_H
#define TASK_HUB_H

/*
 * HUB: the arrows between the modules. It moves every message from the port it
 * was left in to the module it is for, until all are empty, and has no rule of
 * its own but that. This thread's loop is in it; who steps that loop, and for
 * how long, is not its business.
 *
 *   owner's desk --RUN,URGENT,CANCEL--> dispatch --> a loop, here or carried
 *   a loop --PART--> dispatch --> the owner's desk
 *   a loop --ASK--> store ... TaskStore_NextRead, TaskStore_Arrive --> loops
 *   a loop --NEED,LET_GO--> to_library ... TaskHub_Have --> that loop
 *
 * Uses: carrier, desk, dispatch, loop, store, and what they use.
 */

#include "task/task_carrier.h"
#include "task/task_desk.h"
#include "task/task_dispatch.h"
#include "task/task_loop.h"
#include "task/task_store.h"

#define TASK_OWNERS_MAX 4

struct TaskHub
{
    struct TaskLoop here;
    struct TaskDispatch dispatch;
    struct TaskStore store;
    struct TaskDesk* desks[TASK_OWNERS_MAX];
    /* For the library on this thread, each from its `loop`: what the tasks here
     * need, and what a worker's library has not got. */
    struct TaskPort to_library;
    /* NULL: no workers. */
    struct TaskCarrier* carrier;
    int lost[TASK_LOOPS_MAX];
    /* Something was sent to it: it has been started. */
    int used[TASK_LOOPS_MAX];
};

/* `room_here`, `archive_here`: what the tasks on this thread may hold
 * together, and what its archive may keep unused. `carrier` is borrowed. */
void
TaskHub_Init(
    struct TaskHub* hub,
    struct TaskSealedKind const* kinds,
    int kind_count,
    size_t room_here,
    size_t archive_here,
    struct TaskCarrier* carrier);

/* `desk`, borrowed, is its owner's. */
void
TaskHub_AddDesk(
    struct TaskHub* hub,
    struct TaskDesk* desk);

/* Take what the workers sent, and find one that died: once a frame, for a
 * worker's lock is taken. Returns how many messages came. */
int
TaskHub_Listen(struct TaskHub* hub);

/* Move messages until there are none. What the store lacks is the caller's to
 * read. Returns how many moved. */
int
TaskHub_Turn(struct TaskHub* hub);

/* One unit of `run`, then a turn. */
void
TaskHub_Step(
    struct TaskHub* hub,
    struct TaskRun* run);

/* The library's answer to one of to_library's, for `have.loop`. Takes its
 * parcel. */
void
TaskHub_Have(
    struct TaskHub* hub,
    struct TaskMsg have);

/* Take `key` off the shelf, and out of every loop that has it. */
void
TaskHub_Unshelve(
    struct TaskHub* hub,
    uint64_t key);

/* The cache changed: every loop forgets what it has of it. */
void
TaskHub_Forget(struct TaskHub* hub);

void
TaskHub_Clear(struct TaskHub* hub);

#endif
