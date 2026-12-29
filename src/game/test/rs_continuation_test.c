/*
 * THE WORKED EXAMPLE of a continuation (game/rs_continuation.h): the shape
 * every family writes, on a want table with a fake assets loader.
 *
 * PaintTileContinuation is what a packet handler would make for "put model M on
 * tile T once M is here": it carries its own data (the model, a label, the view,
 * the scene serial and the arrival cycle in its header), and its step reads top
 * to bottom -- await the model (and the next link of a chain), exit if
 * cancelled, wait its turn behind an earlier one for the same tile, check the
 * game still wants it (its scene, how late it is), and apply. The game it
 * applies to is a few counters here.
 *
 * Then what the landing queue promises: nothing applies where it asks; the
 * landings go in the order the rows were made; a row the frame has no room for
 * keeps its place; and each of the other waits ends when it should and on a
 * cancel.
 *
 * Run: make -C src test-continuation
 */

#include "task/asyncio.h"
#include "engine/asset_requests.h"
#include "game/rs_continuation.h"
#include "game/rs_pending.h"
#include "ledger/ledger.h"
#include "mem/torirs_mem.h"
#include "task/task_runner.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* platform_x_io.h keeps this opaque; nothing here reads through it. */
struct PlatformX_IO
{
    int unused;
};

void
PlatformX_IO_Pump(struct PlatformX_IO* px)
{
    (void)px;
}

int
PlatformX_IO_Process(
    struct PlatformX_IO* px,
    struct ToriRS_IODoor* door)
{
    (void)px;
    return 0;
}

/* ---- the game, the assets table and its fake loader ---------------------- */

#define LOG_MAX 32

struct Example
{
    /* The loads, and the changes that land. */
    struct TaskRunner runner;
    struct TaskRunner landing;
    struct PlatformX_IO px;
    struct Assets* assets;
    struct RS_Pending* index;
    /* The scene serial of views 0 and 1, and the client's cycle. */
    uint32_t scene_serial[2];
    uint32_t now_cycle;
    /* The loader: models it was asked for, and models that are here. */
    int started[LOG_MAX];
    int started_count;
    int resident[LOG_MAX];
    int resident_count;
    /* What applied, and what exited and why, in order. */
    char log[LOG_MAX][32];
    int log_count;
};

static enum AssetStart
fake_start(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    struct Example* ex = data;
    (void)assets;
    assert(ex->started_count < LOG_MAX);
    ex->started[ex->started_count++] = key.id;
    return ASSET_START_LOADING;
}

static bool
fake_resident(
    void* data,
    struct AssetKey key)
{
    struct Example* ex = data;
    for( int i = 0; i < ex->resident_count; i++ )
        if( ex->resident[i] == key.id )
            return true;
    return false;
}

/* The read for model `id` came back. */
static void
arrive(
    struct Example* ex,
    int id,
    bool ok)
{
    if( ok )
        ex->resident[ex->resident_count++] = id;
    Assets_Finished(ex->assets, AssetKey_Make(ASSET_KIND_MODEL, id, 0), ok);
}

static void
note(
    struct Example* ex,
    char const* label,
    char const* what)
{
    assert(ex->log_count < LOG_MAX);
    snprintf(ex->log[ex->log_count++], sizeof(ex->log[0]), "%s:%s", label, what);
}

static bool
logged(
    struct Example const* ex,
    int at,
    char const* entry)
{
    return at < ex->log_count && strcmp(ex->log[at], entry) == 0;
}

static uint64_t
clock_of(void* ud)
{
    return *(uint64_t*)ud;
}

/* The end of a turn: how many asked. */
static int
ask(struct Example* ex)
{
    return TaskRunner_RunNew(&ex->landing);
}

/* A landing, in the room `ledger` gives, or without limit: how many had a turn. */
static int
land(
    struct Example* ex,
    struct Ledger* ledger)
{
    static uint64_t never;
    long const before = ex->landing.tasks_run;

    TaskRunner_SetClock(&ex->landing, clock_of, &never);
    ex->landing.ledger = ledger;
    (void)TaskRunner_Land(&ex->landing, ledger ? UINT64_MAX : 0);
    ex->landing.ledger = NULL;
    return (int)(ex->landing.tasks_run - before);
}

/* Is there one that the client will move by itself (app_work_left.c)? */
static int
working(struct Example const* ex)
{
    for( struct ToriRS_Task const* t = ex->landing.queue->head; t; t = t->next )
        if( !t->parked || t->park.on == TORIRS_PARK_COUNT ||
            (t->park.on == TORIRS_PARK_TRIGGER && t->park.trigger->owner->kind != TORIRS_OWNER_EXTERNAL) )
            return 1;
    return 0;
}

/* Two turns with nothing between them: the rows ask, then land. */
static void
pump(struct Example* ex)
{
    (void)ask(ex);
    (void)land(ex, NULL);
}

/* The tasks a row waits for. */
static void
run_tasks(struct Example* ex)
{
    while( TaskRunner_Step(&ex->runner) == TASK_RUNNER_PROGRESSED )
        ;
}

static void
example_init(struct Example* ex)
{
    struct AssetLoader loader;

    memset(ex, 0, sizeof(*ex));
    ex->runner.queue = ToriRS_TaskQueue_New();
    ex->runner.pass = ToriRS_Pass_New();
    ex->runner.px = &ex->px;
    ex->runner.parallel = 1;
    ex->landing.queue = ToriRS_TaskQueue_New();
    ex->landing.pass = ToriRS_Pass_New();
    ex->landing.role = TASK_RUNNER_ROLE_LANDING;
    ex->landing.parallel = 1;
    ToriRS_TaskQueue_SetTriggers(ex->landing.queue, ToriRS_TaskQueue_Triggers(ex->runner.queue));
    ToriRS_TaskQueue_SetChildren(ex->landing.queue, ex->runner.queue);
    ex->assets = Assets_New(ToriRS_TaskQueue_Triggers(ex->runner.queue));
    loader.start = fake_start;
    loader.resident = fake_resident;
    loader.data = ex;
    Assets_SetLoader(ex->assets, ASSET_KIND_MODEL, &loader);
    ex->index = RS_Pending_New();
    ex->scene_serial[0] = 5;
    ex->scene_serial[1] = 9;
}

static void
example_free(struct Example* ex)
{
    TEST_ASSERT(ex->runner.queue->head == NULL, "every task ended");
    TEST_ASSERT(RS_Pending_Listed(ex->index) == 0, "every row ended");
    ToriRS_TaskQueue_Free(ex->landing.queue);
    ToriRS_Pass_Free(ex->landing.pass);
    ToriRS_TaskQueue_Free(ex->runner.queue);
    ToriRS_Pass_Free(ex->runner.pass);
    RS_Pending_Free(ex->index);
    Assets_Free(ex->assets);
}

/* ---- THE CONTINUATION ------------------------------------------------------ */

enum
{
    KIND_PAINT_TILE = RS_PENDING_KINDS_TEST_FIRST,
};

struct PaintTileContinuation
{
    struct RS_Continuation cont;
    struct Example* ex;
    /* Its own data, copied from the packet. */
    int model_id;
    /* A chain: the model the first one names, -1 for none. */
    int next_model_id;
    /* Dropped when it would apply more than this many cycles after its
     * packet; 0 for no limit. */
    uint32_t late_limit;
    char label[8];
};

static enum ToriRS_TaskStep
PaintTileContinuation_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct PaintTileContinuation* self = RS_CONTINUATION_OF(struct PaintTileContinuation, task);
    struct RS_Continuation* const row = &self->cont;
    struct Example* ex = self->ex;

    PT_BEGIN(&self->cont.pt);
    /* 1. Wait for what it needs. */
    TASK_AWAIT_ASSET(row, ex->assets, AssetKey_Make(ASSET_KIND_MODEL, self->model_id, 0));
    if( self->next_model_id >= 0 && RS_Continuation_AssetHere(&self->cont) )
        TASK_AWAIT_ASSET(row, ex->assets, AssetKey_Make(ASSET_KIND_MODEL, self->next_model_id, 0));
    /* 2. Cancelled or superseded while it waited. */
    if( RS_Continuation_Cancelled(&self->cont) )
    {
        note(ex, self->label, "cancelled");
        PT_EXIT(&self->cont.pt);
    }
    /* An earlier one for this tile applies first. */
    TASK_AWAIT_TURN(row, ex->index);
    if( RS_Continuation_Cancelled(&self->cont) )
    {
        note(ex, self->label, "cancelled");
        PT_EXIT(&self->cont.pt);
    }
    /* 3. Does the game still want it? */
    if( ex->scene_serial[self->cont.view] != self->cont.scene_serial )
    {
        note(ex, self->label, "scene");
        PT_EXIT(&self->cont.pt);
    }
    if( self->late_limit && RS_Continuation_LateCycles(&self->cont, ex->now_cycle) > self->late_limit )
    {
        note(ex, self->label, "late");
        PT_EXIT(&self->cont.pt);
    }
    /* 4. Apply, reading the asset from the cache now. The policy for a
     * model that failed: the tile draws nothing. */
    if( !RS_Continuation_AssetHere(&self->cont) )
    {
        note(ex, self->label, "absent");
        PT_EXIT(&self->cont.pt);
    }
    assert(fake_resident(ex, AssetKey_Make(ASSET_KIND_MODEL, self->model_id, 0)));
    note(ex, self->label, "applied");
    PT_END(&self->cont.pt);
}

static void
PaintTileContinuation_Free(struct ToriRS_Task* task)
{
    struct PaintTileContinuation* self = RS_CONTINUATION_OF(struct PaintTileContinuation, task);
    RS_Continuation_Release(self->ex->index, self->ex->assets, &self->cont);
    free(self);
}

static struct RS_ContinuationDef const k_PaintTileContinuation = {
    .name = "PaintTileContinuation",
    .vtable = { .step = PaintTileContinuation_Step, .free = PaintTileContinuation_Free },
};

static struct RS_PendingKey
tile_key(
    int view,
    int x)
{
    return RS_PendingKey_View(view, x, 0, 0, 0, 1);
}

/* What the packet handler does: make the row with its own data.
 * `supersede`: a newer packet for the tile replaces what is pending there. */
static struct PaintTileContinuation*
packet_paint_tile(
    struct Example* ex,
    char const* label,
    int view,
    int x,
    int model_id,
    bool supersede)
{
    struct PaintTileContinuation* t = calloc(1, sizeof(*t));

    assert(t);
    t->ex = ex;
    t->model_id = model_id;
    t->next_model_id = -1;
    snprintf(t->label, sizeof(t->label), "%s", label);
    if( supersede )
        (void)RS_Pending_CancelKey(ex->index, KIND_PAINT_TILE, tile_key(view, x));
    RS_Continuation_Start(
        ex->index,
        ex->landing.queue,
        &t->cont,
        &k_PaintTileContinuation,
        KIND_PAINT_TILE,
        tile_key(view, x),
        view,
        ex->scene_serial[view],
        ex->now_cycle);
    return t;
}

/* ---- the cases ----------------------------------------------------------- */

static void
test_applies_when_the_asset_arrives(void)
{
    struct Example ex;
    struct PaintTileContinuation* t;

    example_init(&ex);
    t = packet_paint_tile(&ex, "A", 0, 1, 100, false);
    pump(&ex);
    TEST_ASSERT(ex.log_count == 0, "nothing applies before the model is here");
    TEST_ASSERT(ex.started_count == 1 && ex.started[0] == 100, "one load started");
    TEST_ASSERT(RS_Pending_Find(ex.index, KIND_PAINT_TILE, tile_key(0, 1)) == &t->cont,
        "a later packet finds it pending by kind and key");
    pump(&ex);
    TEST_ASSERT(ex.log_count == 0, "and pumping again does nothing");
    arrive(&ex, 100, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "A:applied") && ex.log_count == 1, "applied once it arrived");
    TEST_ASSERT(RS_Pending_Find(ex.index, KIND_PAINT_TILE, tile_key(0, 1)) == NULL,
        "and is no longer pending");
    example_free(&ex);
}

static void
test_already_here_applies_at_once(void)
{
    struct Example ex;

    example_init(&ex);
    ex.resident[ex.resident_count++] = 100;
    packet_paint_tile(&ex, "A", 0, 1, 100, false);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "A:applied"), "a resident model applies at the first landing");
    TEST_ASSERT(ex.started_count == 0, "with no load");
    example_free(&ex);
}

static void
test_a_newer_one_cancels_it(void)
{
    struct Example ex;

    example_init(&ex);
    packet_paint_tile(&ex, "A", 0, 1, 100, true);
    pump(&ex);
    /* The next packet for the same tile names another model. */
    packet_paint_tile(&ex, "B", 0, 1, 101, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "A:cancelled") && ex.log_count == 1,
        "the older exits at once, without waiting for its load");
    TEST_ASSERT(Assets_InFlight(ex.assets, AssetKey_Make(ASSET_KIND_MODEL, 100, 0)),
        "its load cannot be stopped mid-read");
    arrive(&ex, 100, true);
    pump(&ex);
    TEST_ASSERT(ex.log_count == 1, "and its arrival applies nothing");
    arrive(&ex, 101, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 1, "B:applied") && ex.log_count == 2, "the newer applies");
    example_free(&ex);
}

static void
test_a_cancelled_scope(void)
{
    struct Example ex;

    example_init(&ex);
    packet_paint_tile(&ex, "C", 0, 1, 100, false);
    packet_paint_tile(&ex, "D", 0, 2, 100, false);
    packet_paint_tile(&ex, "E", 1, 1, 100, false);
    pump(&ex);
    /* A rebuild of view 0's scene. */
    TEST_ASSERT(RS_Pending_Cancel(ex.index, RS_PendingScope_Scene(0, 5)) == 2,
        "the rebuild cancels the two of that scene");
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "C:cancelled") && logged(&ex, 1, "D:cancelled") && ex.log_count == 2,
        "both exit");
    arrive(&ex, 100, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 2, "E:applied") && ex.log_count == 3, "the other view's applies");
    example_free(&ex);
}

static void
test_the_scene_moved_on(void)
{
    struct Example ex;

    example_init(&ex);
    packet_paint_tile(&ex, "F", 0, 1, 100, false);
    pump(&ex);
    /* A rebuild finished with nobody cancelling: the body's own check. */
    ex.scene_serial[0] = 6;
    arrive(&ex, 100, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "F:scene") && ex.log_count == 1, "exits: not its scene any more");
    example_free(&ex);
}

static void
test_too_late(void)
{
    struct Example ex;
    struct PaintTileContinuation* g;
    struct PaintTileContinuation* h;

    example_init(&ex);
    ex.now_cycle = 1000;
    g = packet_paint_tile(&ex, "G", 0, 1, 100, false);
    g->late_limit = 50;
    h = packet_paint_tile(&ex, "H", 0, 2, 101, false);
    h->late_limit = 50;
    pump(&ex);
    ex.now_cycle = 1030;
    arrive(&ex, 101, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "H:applied"), "30 cycles late is within its limit");
    ex.now_cycle = 1080;
    arrive(&ex, 100, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 1, "G:late") && ex.log_count == 2, "80 cycles late is dropped");
    example_free(&ex);
}

static void
test_a_failed_load(void)
{
    struct Example ex;

    example_init(&ex);
    packet_paint_tile(&ex, "K", 0, 1, 100, false);
    pump(&ex);
    arrive(&ex, 100, false);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "K:absent") && ex.log_count == 1,
        "the task learns the load failed and applies its policy");
    example_free(&ex);
}

static void
test_a_chain(void)
{
    struct Example ex;
    struct PaintTileContinuation* t;

    example_init(&ex);
    t = packet_paint_tile(&ex, "L", 0, 1, 100, false);
    t->next_model_id = 200;
    pump(&ex);
    arrive(&ex, 100, true);
    pump(&ex);
    TEST_ASSERT(ex.log_count == 0 && ex.started_count == 2 && ex.started[1] == 200,
        "the first link names the second, which is awaited next");
    arrive(&ex, 200, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "L:applied"), "applied after the last link");
    example_free(&ex);
}

static void
test_two_for_one_key_apply_in_order(void)
{
    struct Example ex;

    example_init(&ex);
    /* A loc and then its replacement, both to be applied: no supersede. */
    packet_paint_tile(&ex, "I", 0, 1, 100, false);
    packet_paint_tile(&ex, "J", 0, 1, 101, false);
    pump(&ex);
    arrive(&ex, 101, true);
    pump(&ex);
    TEST_ASSERT(ex.log_count == 0, "the second's model came first, but it waits its turn");
    arrive(&ex, 100, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "I:applied") && logged(&ex, 1, "J:applied") && ex.log_count == 2,
        "the first applies, then the second, at the same landing");

    /* A cancelled earlier one does not hold the later: M was made in the old
     * scene, N for the same tile in the rebuilt one, and the rebuild cancels
     * the old scene's tasks. */
    packet_paint_tile(&ex, "M", 0, 2, 300, false);
    ex.scene_serial[0] = 6;
    packet_paint_tile(&ex, "N", 0, 2, 301, false);
    pump(&ex);
    TEST_ASSERT(RS_Pending_Cancel(ex.index, RS_PendingScope_Scene(0, 5)) == 1, "M only");
    arrive(&ex, 301, true);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 2, "M:cancelled") && logged(&ex, 3, "N:applied") && ex.log_count == 4,
        "with the earlier cancelled, the later applies without it");
    arrive(&ex, 300, true);
    pump(&ex);
    example_free(&ex);
}

/* ---- the landing queue --------------------------------------------------- */

static void
test_nothing_applies_where_it_asks(void)
{
    struct Example ex;

    example_init(&ex);
    ex.resident[ex.resident_count++] = 100;
    packet_paint_tile(&ex, "A", 0, 1, 100, false);
    packet_paint_tile(&ex, "B", 0, 2, 101, false);
    TEST_ASSERT(ex.started_count == 0, "making one asks for nothing");
    TEST_ASSERT(ask(&ex) == 2, "both ask when the turn is over");
    TEST_ASSERT(ex.started_count == 1 && ex.started[0] == 101, "for what is not here");
    TEST_ASSERT(ex.log_count == 0, "and what is here does not land yet");
    TEST_ASSERT(ask(&ex) == 0, "they ask once");
    TEST_ASSERT(working(&ex), "one is ready, one waits for a load");
    TEST_ASSERT(land(&ex, NULL) == 1 && logged(&ex, 0, "A:applied"), "it lands between turns");
    arrive(&ex, 101, true);
    TEST_ASSERT(ex.log_count == 1, "an arrival applies nothing by itself");
    TEST_ASSERT(land(&ex, NULL) == 1 && logged(&ex, 1, "B:applied"), "the next landing does");
    TEST_ASSERT(!working(&ex), "nothing is left to do");
    example_free(&ex);
}

static int
is_the_second(
    void* ud,
    struct ToriRS_Task const* task)
{
    return task == ud;
}

/* What the interface draws lands before the frame's draw list is made; the rest keeps its
 * place for the landing after (App_ContinuationsLandDrawn). */
static void
test_a_landing_of_some(void)
{
    struct Example ex;
    struct PaintTileContinuation* b;

    example_init(&ex);
    ex.resident[ex.resident_count++] = 100;
    packet_paint_tile(&ex, "A", 0, 1, 100, false);
    b = packet_paint_tile(&ex, "B", 0, 2, 100, false);
    (void)ask(&ex);
    TEST_ASSERT(TaskRunner_LandOnly(&ex.landing, is_the_second, &b->cont.task), "one of them had a turn");
    TEST_ASSERT(logged(&ex, 0, "B:applied") && ex.log_count == 1, "the one that was asked for, and no other");
    TEST_ASSERT(!TaskRunner_LandOnly(&ex.landing, is_the_second, NULL), "nothing more of that sort");
    TEST_ASSERT(ask(&ex) == 0, "the one passed over has asked already");
    TEST_ASSERT(land(&ex, NULL) == 1 && logged(&ex, 1, "A:applied"), "and lands with the rest");
    example_free(&ex);
}

static void
test_the_landings_go_in_start_order(void)
{
    struct Example ex;

    example_init(&ex);
    for( int i = 0; i < 4; i++ )
    {
        char label[8];
        snprintf(label, sizeof(label), "%d", i);
        packet_paint_tile(&ex, label, 0, i, 100 + i, false);
    }
    (void)ask(&ex);
    for( int i = 3; i >= 0; i-- )
        arrive(&ex, 100 + i, true);
    TEST_ASSERT(land(&ex, NULL) == 4, "one landing takes all that is here");
    TEST_ASSERT(logged(&ex, 0, "0:applied") && logged(&ex, 1, "1:applied") && logged(&ex, 2, "2:applied") &&
                    logged(&ex, 3, "3:applied"),
        "in the order they were made, not in the order their loads came");
    example_free(&ex);
}

/* The ledger gives one of the two units a frame: the other keeps its place, and
 * a cancelled one is never kept waiting. */
static void
test_a_row_the_frame_has_no_room_for(void)
{
    struct Example ex;
    struct Ledger ledger;
    uint64_t now = 1000;

    example_init(&ex);
    Ledger_Init(&ledger, clock_of, &now);
    Ledger_SetCounted(&ledger, true);
    ledger.kind[0].counted_amount = 1;
    packet_paint_tile(&ex, "A", 0, 1, 100, false);
    packet_paint_tile(&ex, "B", 0, 2, 100, false);
    packet_paint_tile(&ex, "C", 1, 3, 100, false);
    (void)ask(&ex);
    arrive(&ex, 100, true);
    (void)RS_Pending_Cancel(ex.index, RS_PendingScope_View(1));
    Ledger_Open(&ledger, now, 20000);
    TEST_ASSERT(land(&ex, &ledger) == 2, "one unit, and the cancelled one's end");
    TEST_ASSERT(logged(&ex, 0, "A:applied") && logged(&ex, 1, "C:cancelled") && ex.log_count == 2, "the oldest first");
    TEST_ASSERT(land(&ex, &ledger) == 0, "the frame has given all it has");
    now += 20000;
    Ledger_Open(&ledger, now, 20000);
    TEST_ASSERT(land(&ex, &ledger) == 1 && logged(&ex, 2, "B:applied"), "the next frame's");
    example_free(&ex);
}

/* ---- the other waits ----------------------------------------------------- */

enum WaitMode
{
    WAIT_LANDING,
    WAIT_TASK,
    WAIT_REBUILD,
    WAIT_CYCLE,
};

struct WaitContinuation
{
    struct RS_Continuation cont;
    struct Example* ex;
    enum WaitMode mode;
    struct ToriRS_Trigger* built_trigger;
    int const* built;
    struct ToriRS_Clock* clock;
    struct ToriRS_Task* task;
    int steps;
};

static enum ToriRS_TaskStep
WaitContinuation_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct WaitContinuation* self = RS_CONTINUATION_OF(struct WaitContinuation, task);
    struct RS_Continuation* const row = &self->cont;

    self->steps++;
    PT_BEGIN(&self->cont.pt);
    if( self->mode == WAIT_LANDING )
        TASK_AWAIT_LANDING(row);
    else if( self->mode == WAIT_TASK )
    {
        (void)Task_Spawn(&row->task, self->task, &row->spawned);
        TASK_AWAIT_TASKS(row, row->spawned);
    }
    else if( self->mode == WAIT_REBUILD )
        TASK_AWAIT_REBUILD(row, self->built_trigger, *self->built != 0);
    else
        TASK_AWAIT_CYCLE(row, self->clock, 110);
    note(self->ex, "W", RS_Continuation_Cancelled(&self->cont) ? "cancelled" : "applied");
    PT_END(&self->cont.pt);
}

static void
WaitContinuation_Free(struct ToriRS_Task* task)
{
    struct WaitContinuation* self = RS_CONTINUATION_OF(struct WaitContinuation, task);

    RS_Continuation_Release(self->ex->index, self->ex->assets, &self->cont);
    free(self);
}

static struct RS_ContinuationDef const k_WaitContinuation = {
    .name = "WaitContinuation",
    .vtable = { .step = WaitContinuation_Step, .free = WaitContinuation_Free },
};

static struct WaitContinuation*
start_wait(
    struct Example* ex,
    enum WaitMode mode)
{
    struct WaitContinuation* const t = calloc(1, sizeof(*t));

    assert(t);
    t->ex = ex;
    t->mode = mode;
    RS_Continuation_Start(
        ex->index, ex->landing.queue, &t->cont, &k_WaitContinuation, KIND_PAINT_TILE, tile_key(0, 1), 0, 5, 0);
    return t;
}

/* A task that ends when its trigger fires. */
struct Task_Gate
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_Trigger* gate;
};

static enum ToriRS_TaskStep
Task_Gate_Step(
    struct ToriRS_Task* base,
    struct ToriRS_Pass* pass)
{
    struct Task_Gate* self = (struct Task_Gate*)base;

    (void)pass;
    PT_BEGIN(&self->pt);
    TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, self->gate);
    PT_END(&self->pt);
}

static void
Task_Gate_Free(struct ToriRS_Task* base)
{
    free(base);
}

static struct ToriRS_TaskVTable Task_Gate_VTable = {
    .step = Task_Gate_Step,
    .free = Task_Gate_Free,
};

static struct ToriRS_Task*
new_gate(struct ToriRS_Trigger* gate)
{
    struct Task_Gate* const t = calloc(1, sizeof(*t));

    assert(t);
    t->task.vtable = &Task_Gate_VTable;
    strcpy(t->task.name, "Gate");
    t->gate = gate;
    PT_INIT(&t->pt);
    return &t->task;
}

static void
test_awaiting_a_landing(void)
{
    struct Example ex;

    example_init(&ex);
    start_wait(&ex, WAIT_LANDING);
    (void)ask(&ex);
    TEST_ASSERT(ex.log_count == 0, "what waits for nothing else still does not apply where it asks");
    (void)land(&ex, NULL);
    TEST_ASSERT(logged(&ex, 0, "W:applied"), "it lands");
    example_free(&ex);
}

static void
test_awaiting_a_task(void)
{
    struct Example ex;
    struct ToriRS_Trigger gate = { 0 };
    struct ToriRS_TriggerOwner owner = { 0 };

    example_init(&ex);
    ToriRS_Trigger_Init(&gate, "the task's load");
    ToriRS_TriggerOwner_Init(&owner, TORIRS_OWNER_EXTERNAL, "the disk");
    /* NULL: the load has nothing to do. */
    start_wait(&ex, WAIT_TASK);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "W:applied"), "no task is no wait");

    ToriRS_Trigger_Prime(&gate, &owner);
    start_wait(&ex, WAIT_TASK)->task = new_gate(&gate);
    pump(&ex);
    run_tasks(&ex);
    pump(&ex);
    TEST_ASSERT(ex.log_count == 1, "the task runs, the row waits");
    ToriRS_Trigger_Fire(&gate);
    run_tasks(&ex);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 1, "W:applied"), "it lands when the task has ended");

    ToriRS_Trigger_Prime(&gate, &owner);
    start_wait(&ex, WAIT_TASK)->task = new_gate(&gate);
    pump(&ex);
    run_tasks(&ex);
    (void)RS_Pending_Cancel(ex.index, RS_PendingScope_All());
    pump(&ex);
    TEST_ASSERT(logged(&ex, 2, "W:cancelled") && ex.runner.queue->head, "a cancel ends the row, not the task");
    ToriRS_Trigger_Fire(&gate);
    run_tasks(&ex);

    /* The queue goes while one waits for a task. */
    ToriRS_Trigger_Prime(&gate, &owner);
    start_wait(&ex, WAIT_TASK)->task = new_gate(&gate);
    pump(&ex);
    while( ex.landing.queue->head )
        ToriRS_TaskQueue_Remove(ex.landing.queue, ex.landing.queue->head);
    TEST_ASSERT(RS_Pending_Listed(ex.index) == 0, "freed where it stood");
    run_tasks(&ex);
    ToriRS_Trigger_Fire(&gate);
    run_tasks(&ex);
    example_free(&ex);
    ToriRS_TriggerOwner_End(&owner, 0);
}

static void
test_awaiting_a_rebuild(void)
{
    struct Example ex;
    struct ToriRS_Trigger trigger = { 0 };
    struct ToriRS_TriggerOwner first = { 0 };
    struct ToriRS_TriggerOwner second = { 0 };
    int built = 0;

    example_init(&ex);
    ToriRS_Trigger_Init(&trigger, "view 0 built");
    ToriRS_TriggerOwner_Init(&first, TORIRS_OWNER_EXTERNAL, "a rebuild");
    ToriRS_TriggerOwner_Init(&second, TORIRS_OWNER_JOB, "a second rebuild");
    for( int cancel = 0; cancel < 2; cancel++ )
    {
        struct WaitContinuation* const w = start_wait(&ex, WAIT_REBUILD);

        w->built_trigger = &trigger;
        w->built = &built;
        built = 0;
        ToriRS_Trigger_Prime(&trigger, &first);
        pump(&ex);
        TEST_ASSERT(land(&ex, NULL) == 0, "it did not move: a landing loop ends");
        TEST_ASSERT(!working(&ex), "a scene the server has yet to send is no work of ours");
        ToriRS_Trigger_Prime(&trigger, &second);
        pump(&ex);
        TEST_ASSERT(ex.log_count == cancel, "a second rebuild takes over: it waits on");
        TEST_ASSERT(working(&ex), "for one that is under way: the loop goes on for it");
        if( cancel )
            (void)RS_Pending_Cancel(ex.index, RS_PendingScope_View(0));
        built = 1;
        ToriRS_Trigger_Fire(&trigger);
        pump(&ex);
        TEST_ASSERT(logged(&ex, cancel, cancel ? "W:cancelled" : "W:applied"), "built, or cancelled");
    }
    example_free(&ex);
    ToriRS_TriggerOwner_End(&first, 0);
    ToriRS_TriggerOwner_End(&second, 0);
}

static void
test_awaiting_a_cycle(void)
{
    struct Example ex;
    struct ToriRS_Clock clock = { 0 };
    struct WaitContinuation* w;
    int steps;

    example_init(&ex);
    ToriRS_Clock_Init(&clock, "the test cycle", 100);
    w = start_wait(&ex, WAIT_CYCLE);
    w->clock = &clock;
    pump(&ex);
    steps = w->steps;
    ToriRS_Clock_Advance(&clock, 109);
    pump(&ex);
    TEST_ASSERT(w->steps == steps && ex.log_count == 0, "not stepped before its cycle");
    ToriRS_Clock_Advance(&clock, 110);
    pump(&ex);
    TEST_ASSERT(logged(&ex, 0, "W:applied"), "lands once it has come");

    ToriRS_Clock_Init(&clock, "the test cycle", 100);
    start_wait(&ex, WAIT_CYCLE)->clock = &clock;
    pump(&ex);
    (void)RS_Pending_CancelKey(ex.index, KIND_PAINT_TILE, tile_key(0, 1));
    pump(&ex);
    TEST_ASSERT(logged(&ex, 1, "W:cancelled"), "a cancel does not wait for it");
    example_free(&ex);
}

int
main(void)
{
    ToriMem_Init();
    test_applies_when_the_asset_arrives();
    test_already_here_applies_at_once();
    test_a_newer_one_cancels_it();
    test_a_cancelled_scope();
    test_the_scene_moved_on();
    test_too_late();
    test_a_failed_load();
    test_a_chain();
    test_two_for_one_key_apply_in_order();
    test_nothing_applies_where_it_asks();
    test_a_landing_of_some();
    test_the_landings_go_in_start_order();
    test_a_row_the_frame_has_no_room_for();
    test_awaiting_a_landing();
    test_awaiting_a_task();
    test_awaiting_a_rebuild();
    test_awaiting_a_cycle();
    if( g_failures )
    {
        printf("rs_continuation_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("rs_continuation_test: all passed\n");
    ToriMem_Shutdown();
    return 0;
}
