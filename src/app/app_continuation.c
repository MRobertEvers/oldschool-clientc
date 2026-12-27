/*
 * The client's half of a continuation (app/app_continuation.h): the pending
 * index on struct App, adding a task to the parallel queue, its release, and
 * the checks its body makes.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "telemetry/telemetry.h"
#include "app/app_internal.h"
#include "app/app_frame_phases.h"
#include "engine/asset_load_task.h"

#include <assert.h>
#include <stddef.h>

void
App_PendingInit(struct App* app)
{
    assert(app);
    assert(app->assets);
    assert(!app->pending);
    app->pending = RS_Pending_New();
    ToriRS_Clock_Init(&app->triggers.cycle, "the logic cycle", App_ContinuationCycle(app));
    ToriRS_Trigger_Init(&app->triggers.boot_built, "the boot's tree");
    for( int i = 0; i < WORLDVIEW_MAX; i++ )
        ToriRS_Trigger_Init(&app->triggers.view_built[i], i == WORLDVIEW_ROOT ? "the root view's scene" : "a view's scene");
}

void
App_PendingTrace(
    struct App const* app,
    char const* where)
{
    struct RS_PendingStats st;
    struct ToriRS_Task const* task;
    int queued = 0;

    assert(app);
    assert(where);
    if( !TaskRunner_ContractTrace() || !app->pending )
        return;
    st = RS_Pending_Stats(app->pending);
    if( app->frame_runner.queue )
        for( task = app->frame_runner.queue->head; task; task = task->next )
            queued++;
    /* One line: what is still listed and queued here, and the races the
     * index has seen so far (rs_pending.h, RS_PendingStats). */
    TORI_TELEM_LINE(QUEUE_CONTRACT,
        "queue_contract: trace pending %s: listed %d (%d not cancelled), parallel queue %d; cancelled: "
        "all %u scene %u view %u entity %u group %u kind %u key %u, exited %u; turn waits %u\n",
        where,
        RS_Pending_Listed(app->pending),
        RS_Pending_Count(app->pending, 0),
        queued,
        st.cancelled_by_scope[RS_PENDING_SCOPE_ALL],
        st.cancelled_by_scope[RS_PENDING_SCOPE_SCENE],
        st.cancelled_by_scope[RS_PENDING_SCOPE_VIEW],
        st.cancelled_by_scope[RS_PENDING_SCOPE_ENTITY],
        st.cancelled_by_scope[RS_PENDING_SCOPE_GROUP],
        st.cancelled_by_scope[RS_PENDING_SCOPE_KIND],
        st.cancelled_by_key,
        st.cancelled_exited,
        st.turn_waits);
}

enum
{
    APP_GATHER_TRACE_ELEMENTS = 64,
};

static int g_gather_elements[APP_GATHER_TRACE_ELEMENTS];
static int g_gather_element_count;

void
App_ContinuationTraceApplyDuringGather(
    struct App const* app,
    char const* name,
    int element_id)
{
    static unsigned applied;

    assert(app);
    assert(name);
    if( !TaskRunner_ContractTrace() || !App_WorldJobPending(app) )
        return;
    TORI_TELEM_LINE(QUEUE_CONTRACT, "queue_contract: trace %s applies during a background gather onto element %d (%u so far)\n",
            name, element_id, ++applied);
    if( element_id >= 0 && g_gather_element_count < APP_GATHER_TRACE_ELEMENTS )
        g_gather_elements[g_gather_element_count++] = element_id;
}

void
App_ContinuationTraceGatherCommitted(struct App const* app)
{
    assert(app);
    if( !TaskRunner_ContractTrace() )
        return;
    for( int i = 0; i < g_gather_element_count; i++ )
    {
        int const id = g_gather_elements[i];
        struct ToriDraw_SceneElement* el =
            ToriDraw_SceneElementIsLive(app->scene, id) ? ToriDraw_SceneElementGet(app->scene, id) : NULL;
        int const modelled = el && ToriDraw_ModelKindIsFull(el->model.kind) && el->model.u.model.model;

        TORI_TELEM_LINE(QUEUE_CONTRACT, "queue_contract: trace after the commit, element %d applied during the gather: %s\n", id,
                !el ? "gone" : modelled ? "live, with its model" : "live, WITHOUT a model");
    }
    g_gather_element_count = 0;
}

void
App_PendingFree(struct App* app)
{
    assert(app);
    RS_Pending_Free(app->pending);
    app->pending = NULL;
    /* The queues are gone, and every task parked on these left them as it
     * was freed: retiring wakes nothing. */
    ToriRS_Clock_Retire(&app->triggers.cycle);
    ToriRS_Trigger_Retire(&app->triggers.boot_built);
    for( int i = 0; i < WORLDVIEW_MAX; i++ )
    {
        ToriRS_Trigger_Retire(&app->triggers.view_built[i]);
        ToriRS_TriggerOwner_End(&app->triggers.view_awaits[i], 0);
    }
}

struct ToriRS_Clock*
App_CycleClock(struct App* app)
{
    assert(app);
    return &app->triggers.cycle;
}

void
App_CycleClockTick(struct App* app)
{
    assert(app);
    ToriRS_Clock_Advance(&app->triggers.cycle, App_ContinuationCycle(app));
}

struct ToriRS_Trigger*
App_BootBuilt(struct App* app)
{
    assert(app);
    return &app->triggers.boot_built;
}

struct ToriRS_Trigger*
App_ViewBuiltTrigger(
    struct App* app,
    int view)
{
    assert(app);
    if( view < 0 || !WorldviewRegistry_IsLive(&app->worldviews, view) )
        return NULL;
    return &app->triggers.view_built[view];
}

void
App_ViewAwaitsScene(
    struct App* app,
    int view)
{
    struct ToriRS_TriggerOwner* awaits;

    assert(app);
    assert(view > WORLDVIEW_ROOT);
    assert(view < WORLDVIEW_MAX);
    awaits = &app->triggers.view_awaits[view];
    /* The view stands as the owner of its own first scene: it ends when the
     * view is released (App_ViewReleased) or a rebuild of it takes the
     * trigger over (App_ViewRebuildBegin). */
    ToriRS_TriggerOwner_Init(awaits, TORIRS_OWNER_EXTERNAL, "a spawned view awaiting its first REBUILD_WORLDENTITY");
    ToriRS_Trigger_Prime(&app->triggers.view_built[view], awaits);
}

void
App_ViewReleased(
    struct App* app,
    int view)
{
    assert(app);
    assert(app->pending);
    assert(view >= 0);
    assert(view < WORLDVIEW_MAX);
    /* Everything still pending for the view goes with it. Its tasks check
     * the scene by slot and serial, and the next boat to take the slot gets
     * a fresh world whose first scene has the serial this one's had: left
     * listed, a loc change made on this deck would land on that one. */
    (void)RS_Pending_Cancel(app->pending, RS_PendingScope_View(view));
    ToriRS_Trigger_Retire(&app->triggers.view_built[view]);
    ToriRS_TriggerOwner_End(&app->triggers.view_awaits[view], 0);
}

uint32_t
App_ContinuationCycle(struct App const* app)
{
    assert(app);
    return (uint32_t)FrameClockSerial_LogicCycle(&app->frame_clock.serial);
}

void
App_ContinuationDetach(
    struct App* app,
    struct ToriRS_Task* task,
    struct RS_Continuation* cont,
    int kind,
    struct RS_PendingKey key,
    int view)
{
    uint32_t scene_serial = 0;

    assert(app);
    assert(app->pending);
    if( view >= 0 && WorldviewRegistry_IsLive(&app->worldviews, view) )
    {
        struct World const* world = WorldviewRegistry_Get(&app->worldviews, view)->world;
        if( world )
            scene_serial = world->load_seq;
    }
    RS_Continuation_List(app->pending, task, cont, kind, key, view, scene_serial, App_ContinuationCycle(app));
    cont->prof_listed_frame = (uint32_t)FrameClockSerial_RunOnce(&app->frame_clock.serial);
    /* What it does once its asset is here is one unit of the frame's sliced
     * work: small, unless its starter has said what (turn_kind). */
    task->turn_asked = 1;
    App_TaskDetach(app, task);
}

void
App_TaskDetachSave(
    struct App* app,
    struct ToriRS_Task* task)
{
    assert(app);
    assert(task);
    task->finish_at_exit = 1;
    App_TaskDetach(app, task);
}

void
App_TaskDetach(
    struct App* app,
    struct ToriRS_Task* task)
{
    assert(app);
    assert(task);
    assert(app->background_runner.queue);
    assert(app->background_runner.queue->deferred);
    /* THE ONE PLACE a detached task is queued: the DEFERRED queue (the
     * background queue). Nothing awaits it, so nothing holds a frame for it:
     * the queue's one slice a frame, after the draw, steps every ready task
     * at least once and goes round again while the slice lasts. What it
     * awaits by Task_Spawn or inline goes with it; what it asks the assets
     * table for does not -- those are table loads on the parallel queue,
     * always pumped, and it simply waits on them. It never changes queue. */
    ToriRS_TaskQueue_Add(app->background_runner.queue, task);
}

/* The root of `task`'s tree: up its parent links (join_parent: the task
 * awaiting it; inline_parent: the task running it inline) to the queued task
 * nothing on the queue awaits. */
static struct ToriRS_Task const*
app_tree_root(struct ToriRS_Task const* task)
{
    assert(task);
    for( int hops = 0; hops < 256; hops++ )
    {
        if( task->join_parent )
            task = task->join_parent;
        else if( task->inline_parent )
            task = task->inline_parent;
        else
            break;
    }
    return task;
}

/* Is `task` in the job's tree: is its root counted on the job
 * (ToriRS_TaskJob_Start)? */
static int
app_job_tree_has(
    void* ud,
    struct ToriRS_Task const* task)
{
    struct ToriRS_TaskJob const* job = ud;

    assert(job);
    return app_tree_root(task)->join == &job->join;
}

/* Is `task` in the tree of a detached SAVE (App_TaskDetachSave marked its
 * root: ToriRS_Task::finish_at_exit)? */
static int
app_detached_work_has(
    void* ud,
    struct ToriRS_Task const* task)
{
    (void)ud;
    return app_tree_root(task)->finish_at_exit;
}

static int
app_detached_work_count(struct App const* app)
{
    int n = 0;

    for( struct ToriRS_Task const* t = app->background_runner.queue->head; t; t = t->next )
        if( app_detached_work_has(NULL, t) )
            n++;
    return n;
}

/* Run the deferred queue's tasks `only` accepts with no limit, pumping the
 * parallel queue between rounds for the table loads they wait on, until
 * `*done` is 0 or neither queue moves (reads only the platform can answer:
 * the caller comes back, or gives up). */
static void
app_deferred_finish(
    struct App* app,
    int (*only)(
        void* ud,
        struct ToriRS_Task const* task),
    void* ud,
    int const* done)
{
    /* With no limit, the executor's frame budget included: what is finished
     * here is finished now (platform/platform_io_budget.h, FLUSH). */
    int const scope = Platform_IO_BudgetScope(app->frame_runner.px, PLATFORM_IO_SCOPE_FLUSH);

    for( int rounds = 0; *done > 0; rounds++ )
    {
        enum TaskRunnerStat stat;
        int steps = 0;
        int moved = 0;

        /* A runaway backstop, as the parallel pump's: never a bound real
         * work reaches. */
        if( rounds > APP_ASYNC_STEP_LIMIT )
        {
            TaskRunner_ContractBreach("a deferred finish ran past APP_ASYNC_STEP_LIMIT rounds");
            abort();
        }
        stat = TaskRunner_RunTree(&app->background_runner, only, ud, done);
        if( *done <= 0 )
            break;
        (void)app_pump_parallel(app, 0, &steps, &moved);
        if( stat != TASK_RUNNER_PROGRESSED && !moved )
            break;
    }
    (void)Platform_IO_BudgetScope(app->frame_runner.px, scope);
}

void
App_DeferredFinishWhere(
    struct App* app,
    int (*only)(
        void* ud,
        struct ToriRS_Task const* task),
    void* ud)
{
    int left = 0;

    assert(app);
    assert(only);
    for( struct ToriRS_Task const* t = app->background_runner.queue->head; t; t = t->next )
        if( only(ud, t) )
            left++;
    /* Ends when a round moves neither queue: every task `only` accepts has
     * ended, or what is left waits on what nothing here can answer. */
    if( left > 0 )
        app_deferred_finish(app, only, ud, &left);
}

void
App_TaskJobFinish(
    struct App* app,
    struct ToriRS_TaskJob* job)
{
    assert(app);
    assert(job);
    /* The job is finished here, with no limit: its own
     * tasks on the deferred queue (the tree under its root), and the table
     * loads they wait on, which are the parallel queue's and pumped with it
     * as always. Every other deferred task -- continuations, saves -- keeps
     * its slice. Ends when the job's root has ended, or when neither queue
     * moves (reads only the platform can answer: the caller comes back). */
    app_deferred_finish(app, app_job_tree_has, job, &job->join);
}

static int
app_needed_now_collect(
    struct App* app,
    struct AssetNeededNow* nn)
{
    struct ToriRS_Task const* head = app->packet_runner.queue->head;

    assert(app->assets);
    assert(app->background_runner.queue);
    if( !head )
        return 0;
    return AssetNeededNow_Collect(nn, head, app->frame_runner.queue, app->background_runner.queue, app->assets);
}

int
App_IOItemNeededNow(
    void* ud,
    struct ToriRS_IOItem const* item)
{
    struct App* app = ud;
    struct ToriRS_Task const* head;
    struct ToriRS_Task const* owner;

    assert(app);
    assert(item);
    head = app->packet_runner.queue->head;
    /* Nothing on the main queue waits while its head is not parked: the
     * head runs alone and is not running now (its own reads are its batch's,
     * which has no such question). */
    if( !head || !head->parked )
        return 0;
    /* A batch's item is the queued task's own (ToriRS_Task::io). */
    owner = (struct ToriRS_Task const*)((char const*)item - offsetof(struct ToriRS_Task, io));
    return AssetNeededNow_Reaches(head, owner, app->frame_runner.queue, app->background_runner.queue, app->assets);
}

int
App_TaskNeededNowFinish(struct App* app)
{
    struct AssetNeededNow nn;
    long const runs_before = app->background_runner.tasks_run;
    int one = 1;

    assert(app);
    if( !app_needed_now_collect(app, &nn) )
        return 0;
    if( TaskRunner_ContractTrace() >= 2 )
        TORI_TELEM_LINE(QUEUE_CONTRACT, "queue_contract: trace needed now: the main head %s waits on %d detached task(s) (%s%s)\n",
            app->packet_runner.queue->head->name, nn.count, nn.roots[0]->name, nn.count > 1 ? ", ..." : "");
    /* In place, without the clock, and nothing else on the deferred queue:
     * the tasks under the roots, and the parallel queue's loads between
     * rounds, until neither moves. */
    app_deferred_finish(app, AssetNeededNow_Has, &nn, &one);
    return app->background_runner.tasks_run != runs_before;
}

void
App_TaskNeededNowCheck(struct App* app)
{
    struct AssetNeededNow nn;

    assert(app);
    if( !app_needed_now_collect(app, &nn) )
        return;
    /* After the drain, a main head may still wait on detached work only while
     * that work waits itself (a read on the wire): runnable detached work
     * under a parked main head is the queue the drain should have finished. */
    for( struct ToriRS_Task const* t = app->background_runner.queue->head; t; t = t->next )
        if( !t->parked && !t->io.pending && AssetNeededNow_Has(&nn, t) )
        {
            char line[256];

            snprintf(line, sizeof(line),
                "the main head %s waits on the detached task %s, which is ready and was not finished",
                app->packet_runner.queue->head->name, t->name);
            TaskRunner_ContractBreach(line);
            assert(!"a main-queue head waits on runnable detached work");
        }
}

void
App_TaskJobStep(
    struct App* app,
    struct ToriRS_TaskJob* job,
    uint64_t deadline_us)
{
    assert(app);
    assert(job);
    assert(deadline_us != 0);
    /* A slice for the job's own tree, and the parallel queue pumped for the
     * table loads it waits on between rounds; nothing else on the deferred
     * queue is stepped. */
    for( int rounds = 0; job->join > 0; rounds++ )
    {
        enum TaskRunnerStat stat;
        int steps = 0;
        int moved = 0;

        /* A runaway backstop, as the parallel pump's. */
        if( rounds > APP_ASYNC_STEP_LIMIT )
        {
            TaskRunner_ContractBreach("a job's slice ran past APP_ASYNC_STEP_LIMIT rounds");
            abort();
        }
        stat = TaskRunner_RunTreeUntil(&app->background_runner, app_job_tree_has, job, &job->join, deadline_us);
        if( job->join <= 0 || stat == TASK_RUNNER_SPENT || TaskRunner_Now(&app->background_runner) >= deadline_us )
            break;
        (void)app_pump_parallel(app, 0, &steps, &moved);
        if( !moved )
            break;
    }
}

void
App_TaskDetachedFinish(struct App* app)
{
    int left = 0;

    assert(app);
    assert(app->background_runner.queue);
    /* At exit: the detached SAVES (App_TaskDetachSave) are run to their end
     * here, with no limit -- before the deferred queue every detached task
     * ran to a standstill in the frame that queued it, and a save queued in
     * the last frame must still reach the disk. Nothing else: reads,
     * continuations, launches and the world job are left to the teardown,
     * and the parallel queue is not pumped (a save waits on its own write,
     * not on a table load). */
    left = app_detached_work_count(app);
    if( left > 0 )
        (void)TaskRunner_RunTree(&app->background_runner, app_detached_work_has, NULL, &left);
    /* It stopped with both queues still: whatever is left waits on what
     * nothing here can answer. */
    left = app_detached_work_count(app);
    if( left > 0 )
        TORIRS_LOG("app: %d detached task(s) unfinished at exit\n", left);
}

void
App_ContinuationRelease(
    struct App* app,
    struct RS_Continuation* cont)
{
    assert(app);
    app_taskq_stats_continuation(app, cont);
    RS_Continuation_Release(app->pending, app->assets, cont);
}

struct World*
App_ContinuationWorld(
    struct App* app,
    struct RS_Continuation const* cont,
    char const* owner)
{
    assert(app);
    assert(cont);
    assert(cont->view >= 0);
    return app_deferred_land_world(app, cont->view, cont->scene_serial, owner, cont->kind);
}

uint32_t
App_ContinuationLate(
    struct App const* app,
    struct RS_Continuation const* cont)
{
    return RS_Continuation_LateCycles(cont, App_ContinuationCycle(app));
}

uint32_t
App_ContinuationCyclesFor(uint32_t ms)
{
    uint32_t const cycles = (ms + APP_CONTINUATION_CYCLE_MS - 1u) / APP_CONTINUATION_CYCLE_MS;

    return cycles > 0 ? cycles : 1u;
}

struct RS_PendingKey
App_ViewRebuildKey(
    struct App* app,
    int view)
{
    struct RS_PendingKey none = { 0 };

    assert(app);
    if( view < 0 || !WorldviewRegistry_IsLive(&app->worldviews, view) )
        return none;
    return RS_PendingKey_View(
        view, 0, 0, 0, 0, (uint32_t)WorldviewRegistry_Get(&app->worldviews, view)->wire_id);
}

/*
 * TORIRS_QUEUE_CONTRACT_TRACE: one line when a rebuild primes its view's
 * built trigger and one when it ends, naming the owner and, at the end, every
 * task parked on the trigger then -- the run-time evidence that a parallel
 * task reaching its apply during the rebuild waits on the trigger, and is
 * woken by the commit rather than polled.
 */
static void
app_view_rebuild_trace(
    struct App const* app,
    int view,
    char const* what,
    struct ToriRS_TriggerOwner const* priming)
{
    struct ToriRS_Trigger const* trigger;
    struct ToriRS_Task const* sub;
    char names[256];
    int len = 0;
    int n = 0;

    assert(app);
    assert(what);
    if( !TaskRunner_ContractTrace() )
        return;
    assert(view >= 0);
    assert(view < WORLDVIEW_MAX);
    trigger = &app->triggers.view_built[view];
    names[0] = '\0';
    for( sub = trigger->subs; sub; sub = sub->park_next )
    {
        n++;
        if( len < (int)sizeof(names) - 40 )
            len += snprintf(
                names + len, sizeof(names) - (size_t)len, " %s", sub->name[0] ? sub->name : "(unnamed)");
    }
    /* Priming: the new owner, and the older prime it abandons (its waiters
     * wake, find the view primed again and wait again). Ending: the owner
     * that primed it, or "(not primed)". */
    TORI_TELEM_LINE(QUEUE_CONTRACT,
        "queue_contract: trace rebuild view %d %s '%s' owner %s%s%s, %d parked on it%s%s\n",
        view,
        what,
        trigger->name ? trigger->name : "?",
        priming ? ToriRS_TriggerOwner_Name(priming)
                : (trigger->owner ? ToriRS_TriggerOwner_Name(trigger->owner) : "(not primed)"),
        priming && trigger->owner ? "; abandons the prime of " : "",
        priming && trigger->owner ? ToriRS_TriggerOwner_Name(trigger->owner) : "",
        n,
        n ? ":" : "",
        names);
}

void
App_ContinuationRebuildTrace(
    struct App* app,
    struct RS_Continuation const* cont,
    char const* what)
{
    struct Worldview const* wv;
    struct ToriRS_Task const* task;
    int live;

    assert(app);
    assert(cont);
    assert(what);
    if( !TaskRunner_ContractTrace() )
        return;
    task = cont->task;
    live = cont->view >= 0 && WorldviewRegistry_IsLive(&app->worldviews, cont->view);
    wv = live ? WorldviewRegistry_Get(&app->worldviews, cont->view) : NULL;
    TORI_TELEM_LINE(QUEUE_CONTRACT,
        "queue_contract: trace rebuild view %d: %s %s its scene's rebuild%s; made in scene %u, the view "
        "holds scene %u%s%s\n",
        cont->view,
        task && task->name[0] ? task->name : "(unnamed)",
        what,
        task && what[0] == 'w'
            ? (task->woke == TORIRS_WAKE_FIRED       ? " (fired: the commit)"
                  : task->woke == TORIRS_WAKE_ABANDONED ? " (abandoned: its owner ended)"
                                                        : " (cancelled or not parked)")
            : "",
        cont->scene_serial,
        wv && wv->world ? wv->world->load_seq : 0u,
        wv && wv->world && !wv->world->load_complete ? " (still loading)" : "",
        cont->cancelled ? ", cancelled" : "");
}

void
App_ViewRebuildBegin(
    struct App* app,
    struct RS_Continuation* rebuild,
    int view,
    struct ToriRS_TriggerOwner* owner)
{
    uint32_t scene_serial = 0;
    struct World const* world;

    assert(app);
    assert(app->pending);
    assert(rebuild);
    assert(!rebuild->listed);
    assert(WorldviewRegistry_IsLive(&app->worldviews, view));
    world = WorldviewRegistry_Get(&app->worldviews, view)->world;
    if( world )
        scene_serial = world->load_seq;
    RS_Pending_List(
        app->pending,
        rebuild,
        RS_PENDING_KIND_REBUILD,
        App_ViewRebuildKey(app, view),
        view,
        scene_serial,
        App_ContinuationCycle(app));
    /* What a task waiting out this view's rebuild parks on, from here to the
     * commit. A prime the view held for its first scene, or an older
     * rebuild's, is abandoned by this one (its waiters wait again). */
    app_view_rebuild_trace(app, view, "priming", owner);
    ToriRS_Trigger_Prime(&app->triggers.view_built[view], owner);
}

void
App_ViewRebuildEnd(
    struct App* app,
    struct RS_Continuation* rebuild,
    int built)
{
    int view;

    assert(app);
    assert(app->pending);
    assert(rebuild);
    /* Every end of a rebuild comes here, the ones that never began included
     * (a packet task freed before its gather, a job cancelled twice). */
    if( !rebuild->listed )
        return;
    view = rebuild->view;
    RS_Pending_Unlist(app->pending, rebuild);
    /* Built: the waiters' scene is here. Not built: the owner's end abandons
     * the trigger (task_free, ToriRS_TaskJob_End), which is what the
     * waiters need -- they find the view as it is and go on or exit. */
    if( view >= 0 && view < WORLDVIEW_MAX )
        app_view_rebuild_trace(
            app, view, built ? "built, firing" : "ended unbuilt (its owner's end abandons)", NULL);
    if( built && view >= 0 && view < WORLDVIEW_MAX )
        ToriRS_Trigger_FireIfPrimed(&app->triggers.view_built[view]);
}

/*
 * The world a deferred apply belongs to, or NULL when the scene it was aimed
 * at is gone (App_ContinuationWorld is this on a task's header; the effect
 * spawns in app_world_spawn.c call it directly). Three reasons, all guards
 * rather than asserts -- a task cannot be told the world moved under it:
 *
 *   - the VIEW died (a boat despawned);
 *   - a REBUILD replaced the world, and the same tile coordinates now name a
 *     different place (the reference drops its pending spot anims here too);
 *   - a rebuild is IN PROGRESS, and this queue is the one pumping it, so
 *     applying would put an element in a scene being reset.
 *
 * `owner` and `kind` only name the dropped task in the log.
 */
struct World*
app_deferred_land_world(
    struct App* app,
    int view,
    unsigned world_load_seq,
    char const* owner,
    int kind)
{
    struct Worldview* wv;

    assert(app);
    assert(owner);
    if( !WorldviewRegistry_IsLive(&app->worldviews, view) )
        return NULL;
    wv = WorldviewRegistry_Get(&app->worldviews, view);
    if( !wv->world )
        return NULL;
    if( wv->world->load_seq != world_load_seq )
    {
        TORIRS_LOG("%s: kind=%d dropped, scene rebuilt while its assets loaded\n", owner, kind);
        return NULL;
    }
    if( !wv->world->load_complete )
    {
        TORIRS_LOG("%s: kind=%d dropped, scene mid-rebuild\n", owner, kind);
        return NULL;
    }
    return wv->world;
}
