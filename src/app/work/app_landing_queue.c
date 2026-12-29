/*
 * THE LANDING QUEUE: changes that waited for something of their own, and land between two turns of the
 * game. Started with App_WorkWhenHere, found and cancelled by app->pending (game/rs_pending.h), run here.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"

#include <assert.h>

void
app_landing_queue_init(struct App* app)
{
    struct TaskRunner* const landing = &app->landing_queue;

    assert(app);
    assert(!landing->queue);
    landing->pass = ToriRS_Pass_New();
    landing->queue = ToriRS_TaskQueue_New();
    landing->parallel = 1;
    landing->role = TASK_RUNNER_ROLE_LANDING;
    ToriRS_TaskQueue_SetTriggers(landing->queue, &app->trigger_state);
    /* A load that one starts itself is a load like any other. */
    ToriRS_TaskQueue_SetChildren(landing->queue, app->load_queue.queue);
    TaskRunner_SetClock(landing, app_runner_clock, app);
}

void
app_landing_queue_free(struct App* app)
{
    assert(app);
    if( !app->landing_queue.queue )
        return;
    ToriRS_TaskQueue_Free(app->landing_queue.queue);
    ToriRS_Pass_Free(app->landing_queue.pass);
    app->landing_queue.queue = NULL;
    app->landing_queue.pass = NULL;
}

/* The loads that were asked for, to a standstill. */
static void
pump_loads(struct App* app)
{
    int steps = 0;
    int moved = 0;

    if( TaskRunner_HasReady(&app->load_queue) )
        (void)app_load_queue_pump(app, RS_ClientPhase_Booting(&app->phase), &steps, &moved);
}

/* Every one waits, and there is time (TaskRunner::idle). 1: one can go on. */
static int
idle(void* ud)
{
    struct App* const app = ud;

    pump_loads(app);
    return TaskRunner_HasReady(&app->landing_queue);
}

void
App_ContinuationsAsk(struct App* app)
{
    assert(app);
    if( TaskRunner_RunNew(&app->landing_queue) > 0 )
        pump_loads(app);
}

static int
interface_draws(
    void* ud,
    struct ToriRS_Task const* task)
{
    (void)ud;
    /* Every task of this queue is a row (App_WorkWhenHere). */
    return ((struct RS_Continuation const*)(void const*)task)->def->interface_draws;
}

void
App_ContinuationsLandDrawn(struct App* app)
{
    assert(app);
    if( ToriRS_TaskQueue_Empty(app->landing_queue.queue) )
        return;
    App_ContinuationsAsk(app);
    while( TaskRunner_LandOnly(&app->landing_queue, interface_draws, NULL) )
        pump_loads(app);
}

static void
land(
    struct App* app,
    uint64_t deadline_us)
{
    struct TaskRunner* const landing = &app->landing_queue;

    assert(landing->queue);
    if( ToriRS_TaskQueue_Empty(landing->queue) )
        return;
    landing->idle = idle;
    landing->idle_ud = app;
    (void)TaskRunner_Land(landing, deadline_us);
    landing->idle = NULL;
    landing->idle_ud = NULL;
    pump_loads(app);
}

void
App_ContinuationsLand(struct App* app)
{
    assert(app);
    app->landing_queue.ledger = App_SlicesWork(app) ? &app->ledger : NULL;
    land(app, APP_LATER_QUEUE_DEADLINE_NEVER);
    app->landing_queue.ledger = NULL;
}

void
App_ContinuationsLandAll(struct App* app)
{
    assert(app);
    land(app, 0);
}
