#ifndef COOP_HUB_H
#define COOP_HUB_H

/*
 * HUB: the arrows between the modules. It moves every message from the port it
 * was left in to the module it is for, until all are empty, and has no rule of
 * its own but that. This thread's loop is in it; who steps that loop, and for
 * how long, is not its business.
 *
 *   owner's desk --RUN,URGENT,CANCEL--> dispatch --> a loop, here or carried
 *   a loop --PART--> dispatch --> the owner's desk
 *   a loop --ASK--> store ... CoopStore_NextRead, CoopStore_Arrive --> loops
 *   a loop --NEED,LET_GO--> to_library ... CoopHub_Have --> that loop
 *
 * Uses: carrier, desk, dispatch, loop, store, and what they use.
 */

#include "task/task_carrier.h"
#include "task/task_desk.h"
#include "task/task_dispatch.h"
#include "task/task_loop.h"
#include "task/task_store.h"

#define COOP_OWNERS_MAX 4

struct CoopHub
{
    struct CoopLoop here;
    struct CoopDispatch dispatch;
    struct CoopStore store;
    struct CoopDesk* desks[COOP_OWNERS_MAX];
    /* For the library on this thread, each from its `loop`: what the tasks here
     * need, and what a worker's library has not got. */
    struct CoopPort to_library;
    /* NULL: no workers. */
    struct CoopCarrier* carrier;
    int lost[COOP_LOOPS_MAX];
    /* Something was sent to it: it has been started. */
    int used[COOP_LOOPS_MAX];
};

/* `room_here`, `archive_here`: what the tasks on this thread may hold
 * together, and what its archive may keep unused. `carrier` is borrowed. */
void
CoopHub_Init(
    struct CoopHub* hub,
    struct CoopSealedKind const* kinds,
    int kind_count,
    size_t room_here,
    size_t archive_here,
    struct CoopCarrier* carrier);

/* `desk`, borrowed, is its owner's. */
void
CoopHub_AddDesk(
    struct CoopHub* hub,
    struct CoopDesk* desk);

/* Take what the workers sent, and find one that died: once a frame, for a
 * worker's lock is taken. Returns how many messages came. */
int
CoopHub_Listen(struct CoopHub* hub);

/* Move messages until there are none. What the store lacks is the caller's to
 * read. Returns how many moved. */
int
CoopHub_Turn(struct CoopHub* hub);

/* One unit of `run`, then a turn. */
void
CoopHub_Step(
    struct CoopHub* hub,
    struct CoopRun* run);

/* The library's answer to one of to_library's, for `have.loop`. Takes its
 * parcel. */
void
CoopHub_Have(
    struct CoopHub* hub,
    struct CoopMsg have);

/* Take `key` off the shelf, and out of every loop that has it. */
void
CoopHub_Unshelve(
    struct CoopHub* hub,
    uint64_t key);

/* The cache changed: every loop forgets what it has of it. */
void
CoopHub_Forget(struct CoopHub* hub);

void
CoopHub_Clear(struct CoopHub* hub);

#endif
