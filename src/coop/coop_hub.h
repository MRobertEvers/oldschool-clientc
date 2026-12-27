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
 *   a loop --ASK--> store --FETCH--> `fetches` ... CoopStore_Arrive --> loops
 *
 * Uses: carrier, desk, dispatch, loop, store, and what they use.
 */

#include "coop/coop_carrier.h"
#include "coop/coop_desk.h"
#include "coop/coop_dispatch.h"
#include "coop/coop_loop.h"
#include "coop/coop_store.h"

#define COOP_OWNERS_MAX 4

struct CoopHub
{
    struct CoopLoop here;
    struct CoopDispatch dispatch;
    struct CoopStore store;
    struct CoopDesk* desks[COOP_OWNERS_MAX];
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

/* Move messages until there are none. FETCHes stay in `store.to_platform` for
 * the caller. Returns how many moved. */
int
CoopHub_Turn(struct CoopHub* hub);

/* One unit of `run`, then a turn. */
void
CoopHub_Step(
    struct CoopHub* hub,
    struct CoopRun* run);

/* The cache changed: every loop forgets what it has of it. */
void
CoopHub_Forget(struct CoopHub* hub);

void
CoopHub_Clear(struct CoopHub* hub);

#endif
