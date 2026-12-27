#ifndef SRC_APP_APP_CONTINUATION_H
#define SRC_APP_APP_CONTINUATION_H

/*
 * The client's half of a CONTINUATION (game/rs_continuation.h has the shape,
 * game/rs_pending.h the table): when the rows are asked and when they land,
 * which clock one is late by, and whether its scene is still live.
 *
 * THE TABLE is app->pending. A row is made while a packet, a tick or a script
 * runs. When that turn is over it asks the assets table for what it needs
 * (App_ContinuationsAsk): those are loads on the parallel queue. BETWEEN TWO
 * TURNS, never inside one, every row whose loads are here lands, oldest first
 * (App_ContinuationsLand). That is one place in the game's order and three
 * moments of a frame: when the turn is over, after the picture, and before the
 * next turn, once what arrived meanwhile has been taken. Each landing is a unit
 * of the frame's sliced work (ledger/ledger.h). App_Logout cancels all of them.
 *
 * One, in its family's unit (app/app_tasks.h lists them):
 *
 *     static int
 *     XContinuation_Step(struct RS_Continuation* row)
 *     {
 *         struct XContinuation* self = RS_CONTINUATION_OF(struct XContinuation, row);
 *         struct App* app = self->app;
 *
 *         PT_BEGIN(&self->cont.pt);
 *         PT_CONTINUATION_AWAIT_ASSET(app->assets, AssetKey_Make(ASSET_KIND_MODEL, self->model, 0));
 *         if( RS_Continuation_Cancelled(&self->cont) )
 *             PT_EXIT(&self->cont.pt);
 *         struct World* world = App_ContinuationWorld(app, &self->cont, "x");
 *         if( !world || !RS_Continuation_AssetHere(&self->cont) )
 *             PT_EXIT(&self->cont.pt);
 *         ...apply, reading the cache now...
 *         PT_END(&self->cont.pt);
 *     }
 *
 *     static void
 *     XContinuation_Free(struct RS_Continuation* row)
 *     {
 *         struct XContinuation* self = RS_CONTINUATION_OF(struct XContinuation, row);
 *         App_ContinuationRelease(self->app, &self->cont);
 *         ToriMem_Free(ToriMem_Process(), self);
 *     }
 *
 *     // App_XContinuation, what the packet handler calls
 *     RS_Pending_CancelKey(app->pending, APP_CONTINUATION_X, key);   // when newest wins
 *     App_ContinuationStart(app, &task->cont, &k_XContinuation, APP_CONTINUATION_X, key, view);
 *
 * App layer only, included through app/app_internal.h.
 */

#include "game/rs_continuation.h"
#include "game/rs_pending.h"

#include <stdint.h>

struct App;
struct World;

/** Make app->pending (after app->assets), and name app->triggers. */
void
App_PendingInit(struct App* app);

/** TORIRS_QUEUE_CONTRACT_TRACE: one line naming what the pending index still
 *  lists and the races it has seen (RS_PendingStats), `where` (at logout, at
 *  login, at exit). Nothing when the trace is off. */
void
App_PendingTrace(
    struct App const* app,
    char const* where);

/** After the queues are freed, so every parked task has left the triggers it
 *  waited on. What still waits goes with the table. */
void
App_PendingFree(struct App* app);

/** The client cycle a continuation arrives and is late by (the logic
 *  cycle). */
uint32_t
App_ContinuationCycle(struct App const* app);

/**
 * Put `cont` in app->pending as `kind` for `key`, to do what `def` says, with
 * `view` (-1: none) and that view's scene serial (its World.load_seq now; 0 when
 * the view has no world), arriving on this cycle. It returns at once.
 */
void
App_ContinuationStart(
    struct App* app,
    struct RS_Continuation* cont,
    struct RS_ContinuationDef const* def,
    int kind,
    struct RS_PendingKey key,
    int view);

/** The turn is over: the rows it made ask for what they need. */
void
App_ContinuationsAsk(struct App* app);

/** What is ready lands, as far as the frame's ledger lets it; the loads a step
 *  asked for are run, and what they readied goes on. Between turns only. */
void
App_ContinuationsLand(struct App* app);

/** The same with no limit: for a caller that has no frames. */
void
App_ContinuationsLandAll(struct App* app);

/** The one call a continuation's free makes (RS_Continuation_Release on the
 *  client's index and assets table). */
void
App_ContinuationRelease(
    struct App* app,
    struct RS_Continuation* cont);

/**
 * Is my scene still live? The world of the task's view when it is the scene
 * the task was made in and it is fully built, NULL otherwise (the view died,
 * a rebuild replaced the scene, or a rebuild is in progress).
 * `owner` names the task in the log line a drop prints. The task has a view.
 */
/* TORIRS_QUEUE_CONTRACT_TRACE: say that the task `name` applies while a
 * background rebuild is gathering (App_WorldJobPending) -- the race the
 * background queue makes possible, kept visible in a run's log -- onto scene
 * element `element_id` (-1: none to follow). The job's commit then says
 * whether each such element still stands with its model
 * (App_ContinuationTraceGatherCommitted). */
void
App_ContinuationTraceApplyDuringGather(
    struct App const* app,
    char const* name,
    int element_id);

/* The background rebuild committed: what applied during its gather, read
 * back (TORIRS_QUEUE_CONTRACT_TRACE). */
void
App_ContinuationTraceGatherCommitted(struct App const* app);

struct World*
App_ContinuationWorld(
    struct App* app,
    struct RS_Continuation const* cont,
    char const* owner);

/** How late am I: client cycles since the task's packet arrived. */
uint32_t
App_ContinuationLate(
    struct App const* app,
    struct RS_Continuation const* cont);

/* ---- the waits, the client's half (rs_continuation.h has them) ----------- */

/* A client cycle is 20 ms (the logic tick, 50 a second). */
#define APP_CONTINUATION_CYCLE_MS 20u

/** The logic cycle's clock: what PT_APP_CONTINUATION_AWAIT_CYCLE waits for. */
struct ToriRS_Clock*
App_CycleClock(struct App* app);

/** The logic tick began (app_tick_clock, the one place): advance the clock to
 *  App_ContinuationCycle, waking every task due by now. */
void
App_CycleClockTick(struct App* app);

/** Not before logic cycle `due`. */
#define PT_APP_CONTINUATION_AWAIT_CYCLE(app, due) PT_CONTINUATION_AWAIT_CYCLE(App_CycleClock(app), (due))

/** The cycles a pause of `ms` takes, at least one: what a wait that was
 *  stated in milliseconds (an assets back-off) waits as a client cycle. */
uint32_t
App_ContinuationCyclesFor(uint32_t ms);

/**
 * The key a rebuild of `view` is listed under in app->pending
 * (RS_PENDING_KIND_REBUILD): the view and its generation. Shape
 * RS_PENDING_KEY_NONE -- which names no rebuild -- for a view that is not
 * live.
 */
struct RS_PendingKey
App_ViewRebuildKey(
    struct App* app,
    int view);

/** View `view`'s built trigger (struct AppTriggers), or NULL for a view that
 *  is not live. Primed while a rebuild of it is under way, or while it awaits
 *  its first scene. */
struct ToriRS_Trigger*
App_ViewBuiltTrigger(
    struct App* app,
    int view);

/** A view was spawned whose first scene the server has yet to send
 *  (App_WevSpawn): it primes its own built trigger until a rebuild of it
 *  begins or it is released. */
void
App_ViewAwaitsScene(
    struct App* app,
    int view);

/** View `view` is being released (App_WevDespawn): its built trigger's
 *  storage is about to serve another view, so it is retired (its waiters
 *  wake, and find the view gone). */
void
App_ViewReleased(
    struct App* app,
    int view);

/** The boot's built trigger (struct AppTriggers): primed while the client
 *  phase is BOOTING. */
struct ToriRS_Trigger*
App_BootBuilt(struct App* app);

/** PT_CONTINUATION_AWAIT_REBUILD on the row's own view. `built`: the view has a
 *  built scene, or is gone. */
#define PT_APP_CONTINUATION_AWAIT_VIEW_REBUILT(app, built)                                         \
    PT_CONTINUATION_AWAIT_REBUILD(App_ViewBuiltTrigger((app), self->cont.view), (built))

#endif /* SRC_APP_APP_CONTINUATION_H */
