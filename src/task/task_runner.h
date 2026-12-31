#ifndef SRC_TASK_RUNNER_H
#define SRC_TASK_RUNNER_H

#include "telemetry/telemetry.h"
#include "task/asyncio.h"
#include "perf/long_frame.h"
#include "platform/platform_io.h"
#include "task/task_runner_telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The one way a task queue is driven.
 *
 * A pass (TaskRunner_Step) is three things in a row, and the two seams are
 * the platform's two calls:
 *
 *   1. Platform_IO_Pump    -- answers that arrived since the last pass land,
 *                             and the door wakes who waits for them.
 *   2. run what is ready   -- the oldest, and the oldest again; the reads
 *                             they ask for collect at the door.
 *   3. Platform_IO_Process -- those reads go out together.
 *
 * On the desktop Process answers a disk read before it returns and only a
 * remote miss (JS5, on-demand) is left pending; in the browser every read
 * is left pending and lands between passes. The runner does not know which,
 * and does not ask.
 *
 * THE QUEUES of the App, and what the runner enforces for each (the
 * frame contract is stated once, in app/work/app_work.h; `role`
 * below is how a runner knows which one it is):
 *
 *   MAIN (app->main_queue)  strict FIFO (`parallel` 0): EVERY root of
 *       work the client must finish before it draws or goes on starts here
 *       -- a packet, the boot, a follow-up (TaskRunner_Post) -- and only its head
 *       runs. The server chose the order of VARP, PLAYER_INFO, VARP and the
 *       client applies it even when the middle one waits on a model
 *       (game/test/task_order_test.c). A client script is no task: it is a
 *       call that has its turn between two of them (game/cs2_call.h), so one
 *       raised behind a packet runs after it, whatever it waits on. It is drained (the App's one drain,
 *       App_MainQueueDrain) until a task asks for a frame (RENDER), its head
 *       waits, or it is empty -- the boot runs here for that reason. The only
 *       queue on which a task may ask for a frame.
 *   LOAD (app->load_queue)  overlapping (`parallel` 1): IO-heavy work
 *       that must not hold the main queue: the children a main-queue task
 *       awaits (Task_Spawn: the main queue's children queue). DRAINED: each pump steps every
 *       task that can run, then keeps stepping until every task is done or
 *       PARKED -- on its read, a trigger, a count or a cycle (task_trigger.h).
 *       No clock, no step count a real frame reaches, no task's request ends
 *       it. A parked task costs nothing. The oldest that is ready goes first,
 *       and that is all the order there is: nothing that must run in turn is
 *       put here.
 *   LATER (app->later_queue)  overlapping: CPU-heavy work, GIVEN
 *       TIME: each pump (TaskRunner_RunUntil) steps every task that can run
 *       ONCE whatever the clock says, then keeps stepping until every task is
 *       done or the slice is up. The only queue whose passes carry a
 *       deadline. A task names its next unit of work (TASK_YIELD_BEFORE) and
 *       the pass asks whether that fits; if not, every task of that kind of
 *       unit waits for the next pump, and the others go on.
 *
 *   LANDING (app->landing_queue)  overlapping, and given time like LATER: changes that
 *       waited for something of their own (App_WorkWhenHere). A new one asks for what it
 *       needs as the turn that made it ends (TaskRunner_RunNew); it lands between two
 *       turns, oldest first, each as a unit the ledger may refuse (TaskRunner_Land).
 *
 * A pump is TaskRunner_PumpBegin .. TaskRunner_PumpEnd; the runner numbers
 * them and stamps each task with the pump it last had a turn in
 * (ToriRS_Task::turn), which is how a timed pass knows whom it may pass over
 * when the slice is up (only those that have had their turn) and how
 * PumpEnd checks the guarantee. A runner with no role (a test's) is held to
 * none of the role checks.
 */
struct TaskRunner
{
    struct ToriRS_TaskQueue* queue;
    struct ToriRS_Pass* pass;
    Platform_IO* px;
    /** 0: in turn, the head alone. 1: the oldest that is ready. */
    int parallel;
    /* The MAIN queue's alone: a client script has been raised (or the
     * transmit handlers pumped, RS_CS2_PumpTransmits) and the tree must not
     * be published until the script settle has reached its fixed point --
     * the main queue drained, the transmits pumped, the layout resolved, no
     * follow-up posted (app_settle_cs2_frame clears it there). A packet, the
     * boot or a follow-up posted with TaskRunner_Post does not arm it. */
    int frame_settle_pending;
    /** How many tasks have been posted (TaskRunner_Post): the number of the
     *  last one. A client script raised now runs after it and before the
     *  next (game/cs2_call.h). */
    uint64_t posted;
    /** The owner's latch: the work it last settled on this queue did not reach
     * a fixed point, and part of it is still parked (TaskRunner_SetHadWork).
     * The runner itself never sets or reads it; the queue's owner does, after
     * a settle or a pump. A queue whose owner never settles a transaction on
     * it leaves it zero. */
    int had_work;
    /** Did the last Step (or any pass of the last SettleFrame) run anything? */
    int progressed;
    /* Passes this queue has run and the tasks it has stepped: what the
     * frame's pumps read to tell whether a pump moved anything
     * (app_main_queue.c, the main queue's drain). Behaviour, kept whatever
     * telemetry says. */
    long passes;
    long tasks_run;
    /* Telemetry's task_runner source (task_runner_telemetry.h). */
    struct TaskRunnerTelemetry telemetry;
    /* What this queue measures about the tasks it runs: the slow-task line,
     * the compute check, the longest step and the unit meter. Touched only
     * in a TASK_PROFILING build (task_profiling.h). */
    struct TaskRunnerProf prof;

    /** Which of the App's queues this is (enum TaskRunnerRole); 0 for a
     *  runner that is none of them. Changes only what is asserted and what
     *  ends a pump, never whose turn it is (`parallel` decides that). */
    int role;
    /** The pump in progress, or the last one (never 0 once one has begun). */
    uint32_t pump;
    /** Between TaskRunner_PumpBegin and TaskRunner_PumpEnd. */
    int in_pump;
    /** A pass of this runner is on the stack: a task of THIS queue is
     *  running (the "who steps the later queue" check reads it). */
    int stepping;
    /** Why the last pump ended (TORIRS_QUEUE_CONTRACT_TRACE). */
    char const* pump_end;
    /** While set (TaskRunner_RunTree), a pass runs only the tasks `only`
     *  accepts; the rest are passed over as if they waited. */
    int (*only)(
        void* ud,
        struct ToriRS_Task const* task);
    void* only_ud;
    /** The landing queue's: primed while its new tasks wait for a pass that is open
     *  (TaskRunner_RunNew), and fired by one (TaskRunner_Land). */
    struct ToriRS_Trigger opens;
    struct ToriRS_TriggerOwner opens_owner;
    /** While set (TaskRunner_RunWaited), only the tasks that the main queue waits for
     *  have a turn. */
    int waited_only;
    /** Of `passes`, those it made (TaskRunner_PassesUnasked). */
    long waited_passes;
    /** While set, a pass with a deadline is the frame ledger's
     *  (ToriRS_Slice::ledger): each unit of a task on this queue asks it. */
    struct Ledger* ledger;
    /** While set (the frame's later-queue pass, app_later_queue_pass): a
     *  pump (TaskRunner_RunUntil) whose tasks are all parked, with time left
     *  in its slice, asks this to move what they wait on -- the load
     *  queue's loads -- and goes on in the SAME pump if it did: a task it
     *  readied has had its turn, so it is stepped again only while the slice
     *  lasts. Returns 1 when it moved anything. */
    int (*idle)(void* ud);
    void* idle_ud;
};

/* Which queue a runner is. 0 (none) is a runner of a test or a private
 * runner (the inventory drag's): it is held to no role's rules. */
enum TaskRunnerRole
{
    TASK_RUNNER_ROLE_NONE = 0,
    TASK_RUNNER_ROLE_MAIN,
    TASK_RUNNER_ROLE_LOAD,
    TASK_RUNNER_ROLE_LATER,
    TASK_RUNNER_ROLE_LANDING,
};

/* Is it given time: may a unit of its tasks be refused? */
static inline int
TaskRunner_RoleSliced(int role)
{
    return role == TASK_RUNNER_ROLE_LATER || role == TASK_RUNNER_ROLE_LANDING || role == TASK_RUNNER_ROLE_NONE;
}

/* The most reads one pass with a deadline queues before no task has another turn,
 * so that what Process has to answer at its end stays inside a slice. A
 * task that has not yet had its turn this pump is run past it all the same
 * (the pump guarantee). */
#define TASK_RUNNER_SLICE_READS_MAX 128

enum TaskRunnerStat
{
    /** The queue is empty. */
    TASK_RUNNER_IDLE = 0,
    /** The pass ran something. More may be ready now: step again. */
    TASK_RUNNER_PROGRESSED,
    /** Nothing ran: every task left is PARKED -- on a read the platform has
     *  not answered, or on a trigger, a count or a cycle (task_trigger.h).
     *  Only what it parked on can move it: a read landing (the platform), a
     *  trigger firing, a count reaching zero, a clock advancing. Stepping
     *  again before one of those happens runs nothing. */
    TASK_RUNNER_WAITING,
    /** A task on the MAIN queue waits for a frame to be shown, and said what
     *  should be on it (TaskRunner_FrameAsked). The main queue's pump
     *  stops here so the frame is actually seen. No other queue returns it:
     *  there the request is a contract violation, reported and run past. */
    TASK_RUNNER_RENDER,
    /** The pass's slice ran out with ready work still queued (only a pass
     *  given a deadline, TaskRunner_StepUntil). Not progress: stepping again
     *  inside the same slice is exactly what the deadline forbids. The
     *  LATER queue's alone (and a role-less test runner's): it is the
     *  only queue that is time-sliced. */
    TASK_RUNNER_SPENT,
};

/* ---- the frame contract's run-time checks (TORIRS_QUEUE_CONTRACT_*) ----
 *
 * In the style of the UI scan meter (CLAUDE.md): a breach prints one
 * `queue_contract:` line naming the site and the task, a debug build asserts,
 * TORIRS_QUEUE_CONTRACT_STRICT=1 aborts in any build, and
 * TORIRS_QUEUE_CONTRACT_TRACE=1 prints why each pump ended and what it left
 * (2: every pump, not only those that left work behind).
 */
static inline int
TaskRunner_ContractStrict(void)
{
    static int strict = -1;
    if( strict < 0 )
    {
        char const* env = getenv("TORIRS_QUEUE_CONTRACT_STRICT");
        strict = (env && env[0] && env[0] != '0') ? 1 : 0;
    }
    return strict;
}

/* TORIRS_QUEUE_CONTRACT_TRACE's level: telemetry's queue_contract source
 * (its alias). 0 with the source off; one load and a branch. */
static inline int
TaskRunner_ContractTrace(void)
{
    return ToriTelemetry_Level(TORI_TELEM_SRC_QUEUE_CONTRACT);
}

/* One breach: the line, then an abort when strict. The caller asserts
 * straight after, so a debug build stops at the frame that broke it. */
static inline void
TaskRunner_ContractBreach(char const* line)
{
    assert(line);
    fprintf(stderr, "queue_contract: %s\n", line);
    fflush(stderr);
    if( TaskRunner_ContractStrict() )
        abort();
}

static inline char const*
TaskRunner_RoleName(int role)
{
    if( role == TASK_RUNNER_ROLE_MAIN )
        return "main";
    if( role == TASK_RUNNER_ROLE_LOAD )
        return "load";
    if( role == TASK_RUNNER_ROLE_LATER )
        return "later";
    if( role == TASK_RUNNER_ROLE_LANDING )
        return "landing";
    return "unnamed";
}

/*
 * The frame contract's "who steps the later queue" check: it is given
 * time by its own pump and by nothing else -- never from inside a task of
 * any queue (a runner's `stepping`), nor from inside a site the App names
 * while it runs (`site`: the script settle, a logic tick and so the packet
 * pump, the load-queue pump; NULL outside them). `owner` is 1 only for a job's
 * owner finishing its own job at its deadline (App_WorldJobPoll), the one
 * exception, which is allowed from a site but never from inside a task.
 */
static inline void
TaskRunner_CheckLaterQueueEntry(
    struct TaskRunner const* main_queue,
    struct TaskRunner const* load_queue,
    struct TaskRunner const* later_queue,
    char const* site,
    int owner)
{
    char line[192];

    assert(main_queue);
    assert(load_queue);
    assert(later_queue);
    if( main_queue->stepping || load_queue->stepping || later_queue->stepping )
    {
        snprintf(
            line,
            sizeof(line),
            "the later queue was stepped from inside a task of the %s queue",
            main_queue->stepping ? "main" : load_queue->stepping ? "load" : "later");
        TaskRunner_ContractBreach(line);
        assert(!main_queue->stepping);
        assert(!load_queue->stepping);
        assert(!later_queue->stepping);
    }
    if( site && !owner )
    {
        snprintf(line, sizeof(line), "the later queue was stepped from inside %s", site);
        TaskRunner_ContractBreach(line);
        assert(!site);
    }
}

/* How many passes this queue has had, but for those of what the main queue waits for
 * (TaskRunner_RunWaited), which may run wherever the main queue does. */
static inline long
TaskRunner_PassesUnasked(struct TaskRunner const* runner)
{
    assert(runner);
    return runner->passes - runner->waited_passes;
}

/*
 * The between-frames pump's check (App_PumpAsync from_frame 0: the browser's
 * torirs_web_io_pump, the native loop's naps), on its way out: how many passes
 * of the later queue it ran that the main queue did not wait for
 * (TaskRunner_PassesUnasked). None: that queue is given its time by the frame's
 * ledger (the web's landed step, which asks the ledger itself, is not counted).
 */
static inline void
TaskRunner_CheckBetweenFramesExit(long later_passes)
{
    char line[192];

    assert(later_passes >= 0);
    if( later_passes == 0 )
        return;
    snprintf(
        line, sizeof(line), "the between-frames pump stepped the later queue (%ld passes)", later_passes);
    TaskRunner_ContractBreach(line);
    assert(later_passes == 0);
}

/*
 * Give a queue a clock, so its passes can be given a deadline.
 *
 * `now_us` is any monotonic microsecond clock; the client's is the
 * platform's, a test's is a counter it advances itself. A queue with no clock
 * can still be stepped, but not with a deadline.
 */
static inline void
TaskRunner_SetClock(
    struct TaskRunner* runner,
    uint64_t (*now_us)(void* ud),
    void* now_ud)
{
    assert(runner);
    assert(runner->pass);
    assert(now_us);
    runner->pass->slice.now_us = now_us;
    runner->pass->slice.now_ud = now_ud;
}

static inline uint64_t
TaskRunner_Now(struct TaskRunner const* runner)
{
    assert(runner);
    assert(runner->pass);
    assert(runner->pass->slice.now_us);
    return runner->pass->slice.now_us(runner->pass->slice.now_ud);
}

/*
 * Post `task` at the tail of the MAIN queue: a root of work the client
 * finishes before it draws or goes on -- a packet, the boot, a follow-up a
 * packet queues behind itself.
 *
 * The queue is a strict FIFO and only its head runs, so a posted task waits
 * for every task posted before it to END, whatever that one waits on: the
 * server's order for packets.
 *
 * Asserted onto a FIFO: on an overlapping queue nothing would keep the order.
 *
 * What a task is does not matter once it is posted: a parked head -- packet,
 * mount or boot -- withholds the frame and holds back the logic
 * tick's hooks (app_turn_tick) while it waits, and never pauses the logic
 * ticks themselves.
 */
static inline void
TaskRunner_Post(
    struct TaskRunner* runner,
    struct ToriRS_Task* task)
{
    assert(runner);
    assert(task);
    assert(!runner->parallel);
    task->number = ++runner->posted;
    ToriRS_TaskQueue_Add(runner->queue, task);
}

/** The number of the last task posted (0: none yet). */
static inline uint64_t
TaskRunner_Posted(struct TaskRunner const* runner)
{
    assert(runner);
    return runner->posted;
}

/** The number of the task whose turn it is, or past every number there will be
 *  when the queue is empty: what was raised before it (raised at a number
 *  below) may run now. */
static inline uint64_t
TaskRunner_HeadNumber(struct TaskRunner const* runner)
{
    assert(runner);
    assert(!runner->parallel);
    return runner->queue->head ? runner->queue->head->number : UINT64_MAX;
}

/* What the last task of this queue to ask for a frame asked to be on it, or
 * nothing yet (TORIRS_RENDER_NONE). */
static inline struct ToriRS_FrameAsk const*
TaskRunner_FrameAsked(struct TaskRunner const* runner)
{
    assert(runner);
    assert(runner->pass);
    return &runner->pass->frame;
}

/* Does a task on this queue wait for a frame that has not been shown yet? */
static inline int
TaskRunner_RenderOwed(struct TaskRunner const* runner)
{
    return TaskRunner_FrameAsked(runner)->shown.subs != NULL;
}

/* The owner's word that a frame has been shown: a task that waits for one goes
 * on. The frame says it at its end (App_RunOnce), so a request made between
 * frames is paid by the next frame, not by the pump at that frame's top. */
static inline void
TaskRunner_RenderShown(struct TaskRunner* runner)
{
    assert(runner);
    assert(runner->pass);
    ToriRS_Trigger_FireIfPrimed(&runner->pass->frame.shown);
}

/* Latch, or clear, the owner's "last pump left work parked" (`had_work`). */
static inline void
TaskRunner_SetHadWork(
    struct TaskRunner* runner,
    int had_work)
{
    assert(runner);
    runner->had_work = had_work;
}

/* Did the owner's last pump of this queue leave work parked? */
static inline int
TaskRunner_HadWork(struct TaskRunner const* runner)
{
    assert(runner);
    return runner->had_work;
}

/** Is a task on this queue ready, that is, not parked? */
static inline int
TaskRunner_HasReady(struct TaskRunner const* runner)
{
    assert(runner);
    assert(runner->queue);
    return runner->queue->ready.count > 0 || ToriRS_TaskQueue_SealedReady(runner->queue);
}

/*
 * The frame contract's "the load queue is drained every frame", checked
 * where a frame is PUBLISHED (`site`): no task a pump has stepped may be
 * ready then -- every one is done, or parked on its read, a trigger, a count
 * or a cycle. A ready task that has had a turn is one a pump left behind (a
 * main-queue drain that stops once its head has moved, a packet that readied
 * it), applied a frame late; the breach line names it and a debug build
 * asserts.
 *
 * A task never stepped (`turn` 0) is passed over: it was added after the
 * frame's last pump, by the walk that builds what is published (an asset the
 * emit asked for as it drew: AssetLoad:config, a sprite). That is the one
 * path that cannot pump before its publish: the emit list is already built,
 * and a pump after it would change the scene the platform renders under it.
 * Such a task starts at the next frame's top pump and never holds a frame.
 */
static inline void
TaskRunner_CheckPublishedAtStandstill(
    struct TaskRunner const* load_queue,
    char const* site)
{
    struct ToriRS_Task const* task;

    assert(load_queue);
    assert(load_queue->queue);
    assert(site);
    task = ToriRS_TaskQueue_EachReady(load_queue->queue, NULL);
    while( task && task->ready.turn == 0 )
        task = ToriRS_TaskQueue_EachReady(load_queue->queue, task);
    if( task )
    {
        char line[192];

        snprintf(
            line,
            sizeof(line),
            "%s published a frame over a ready load-queue task %s: the load queue was not "
            "pumped to a standstill",
            site,
            task->name[0] ? task->name : "(unnamed)");
        TaskRunner_ContractBreach(line);
        assert(!task);
    }
}

/** Is the ready task at `place` owed a turn in this pump? One that had it is not, nor one
 *  whose kind of unit was refused in it. */
static inline int
task_runner_owes(
    struct TaskRunner const* runner,
    struct TaskReady const* place)
{
    if( place->turn == runner->pump )
        return 0;
    return place->row == 0 || !(runner->pass->slice.refused >> (place->row - 1) & 1u);
}

static inline int
task_runner_owes_any(
    struct TaskRunner const* runner,
    struct TaskReadyList const* list)
{
    for( struct TaskReady const* place = TaskReadyList_Each(list, NULL); place;
         place = TaskReadyList_Each(list, place) )
        if( task_runner_owes(runner, place) )
            return 1;
    return 0;
}

/** Is a task on this queue owed a turn in this pump? */
static inline int
TaskRunner_HasReadyWithoutTurn(struct TaskRunner const* runner)
{
    assert(runner);
    assert(runner->queue);
    return task_runner_owes_any(runner, &runner->queue->ready) ||
           (runner->queue->sealed && task_runner_owes_any(runner, runner->queue->sealed));
}

/** How many tasks on this queue have a read on the wire. Diagnostics. */
static inline int
TaskRunner_ReadsOutstanding(struct TaskRunner const* runner)
{
    struct ToriRS_Task const* task;
    int count = 0;

    assert(runner);
    assert(runner->queue);
    for( task = runner->queue->head; task; task = task->next )
        if( task->parked && task->park.kind == TORIRS_TASK_WAIT_READ )
            count++;
    return count;
}

/*
 * Begin a pump: the span over which the pump guarantee is kept (every task
 * that can run gets a turn) and, at TaskRunner_PumpEnd, checked. Numbered,
 * so a task's `turn` says whether it has had its turn in this one.
 */
static inline void
TaskRunner_PumpBegin(struct TaskRunner* runner)
{
    assert(runner);
    assert(!runner->in_pump);
    runner->in_pump = 1;
    runner->pump++;
    if( runner->pump == 0 )
        runner->pump = 1;
    if( runner->pass )
        runner->pass->slice.refused = 0u;
}

/* What the runner measures (TASK_PROFILING): empty without the switch. */
#include "task/task_runner_profiling.h"


/*
 * WHAT A WAIT MAY BE ON, by queue: checked when a task has parked.
 *
 *   - Only later-queue work waits on the CLOCK. A main- or load-queue task
 *     parked on a client cycle would hold what awaits it -- a packet, a
 *     frame -- on game time.
 *   - A MAIN-queue task never parks on a trigger a LATER task owns: the
 *     main queue would then wait on sliced work (one slice a frame), which
 *     the owner's rule forbids. (A count on a loader's decode half on the
 *     later queue is the heavy-half case the rule allows: a join, not a
 *     trigger.)
 *   - Only a MAIN-queue task waits for a frame: its pump ends there, so that
 *     the frame is seen. A breach elsewhere is run past: the wait is over.
 *
 * A breach is a contract line and an assert (TaskRunner_ContractBreach).
 */
static inline void
task_runner_check_park(
    struct TaskRunner* runner,
    struct ToriRS_Task const* task)
{
    char line[256];

    assert(runner);
    assert(task);
    if( !task->parked )
        return;
    if( task->park.kind == TORIRS_TASK_WAIT_FRAME && runner->role != TASK_RUNNER_ROLE_MAIN &&
        runner->role != TASK_RUNNER_ROLE_NONE )
    {
        snprintf(
            line,
            sizeof(line),
            "%s on the %s queue waits for a frame: only the main queue's tasks may",
            task->name[0] ? task->name : "(unnamed)",
            TaskRunner_RoleName(runner->role));
        TaskRunner_ContractBreach(line);
        assert(task->park.kind != TORIRS_TASK_WAIT_FRAME);
        TaskRunner_RenderShown(runner);
        return;
    }
    if( runner->role != TASK_RUNNER_ROLE_MAIN && runner->role != TASK_RUNNER_ROLE_LOAD )
        return;
    if( task->park.on == TORIRS_PARK_CYCLE )
    {
        snprintf(
            line,
            sizeof(line),
            "%s on the %s queue waits on a client cycle: only later-queue work waits on the clock",
            task->name[0] ? task->name : "(unnamed)",
            TaskRunner_RoleName(runner->role));
        TaskRunner_ContractBreach(line);
        assert(task->park.on != TORIRS_PARK_CYCLE);
    }
    if( runner->role == TASK_RUNNER_ROLE_MAIN && task->park.on == TORIRS_PARK_TRIGGER && task->park.trigger &&
        task->park.trigger->owner && task->park.trigger->owner->kind == TORIRS_OWNER_TASK &&
        task->park.trigger->owner->task && Task_OnLaterQueue(task->park.trigger->owner->task) )
    {
        struct ToriRS_Task const* owner = task->park.trigger->owner->task;

        snprintf(
            line,
            sizeof(line),
            "%s on the main queue waits on trigger '%s', owned by the later task %s",
            task->name[0] ? task->name : "(unnamed)",
            task->park.trigger->name ? task->park.trigger->name : "(unnamed)",
            owner->name[0] ? owner->name : "(unnamed)");
        TaskRunner_ContractBreach(line);
        assert(!Task_OnLaterQueue(owner));
    }
}

/*
 * A task's next unit was refused: it has no other turn until the next pump. Only a
 * queue that is given time refuses one.
 */
static inline void
task_runner_refused(
    struct TaskRunner* runner,
    struct ToriRS_Task* task)
{
    char line[192];

    task->ready.spent_pump = runner->pump;
    if( TaskRunner_RoleSliced(runner->role) )
        return;
    snprintf(
        line,
        sizeof(line),
        "%s on the %s queue stopped for a slice: only the later and the landing queue are given one",
        task->name[0] ? task->name : "(unnamed)",
        TaskRunner_RoleName(runner->role));
    TaskRunner_ContractBreach(line);
    assert(TaskRunner_RoleSliced(runner->role));
    task->ready.spent_pump = 0;
}

/* What a pass asks of a task before it is given a turn, and what it saw. */
struct TaskRunnerChoice
{
    struct TaskRunner* runner;
    int timed;
    /* It is a sealed task's turn. */
    int sealed;
    /* Is the slice over? -1: not looked at since the last turn. */
    int over;
    /* One was passed over because it is, or until the next pump. */
    int spent;
    int waits_for_pump;
};

static inline int
task_runner_may(
    void* user,
    struct TaskReady const* place)
{
    struct TaskRunnerChoice* const choice = (struct TaskRunnerChoice*)user;
    struct TaskRunner* const runner = choice->runner;

    /* A pass for one tree of work (TaskRunner_RunTree): the rest of the queue is left
     * alone, and its sealed tasks are not asked about. */
    if( runner->only && !runner->only(runner->only_ud, TASK_READY_OF(place, struct ToriRS_Task const, ready)) )
        return 0;
    if( place->gave_way == runner->passes )
        return 0;
    /* Only those that have had no turn yet (TaskRunner_RunNew). */
    if( runner->pass->slice.closed && place->turn != 0u )
        return 0;
    if( place->row == TASK_READY_WAITED )
        return 1;
    if( runner->in_pump && place->spent_pump == runner->pump )
    {
        choice->waits_for_pump = 1;
        return 0;
    }
    if( !choice->timed || place->turn != runner->pump )
        return 1;
    /* It had its turn in this pump: another only while there is time, and the pass has
     * not asked for more reads than one may. */
    if( choice->over < 0 )
        choice->over = ToriRS_SliceOver(&runner->pass->slice);
    if( choice->over )
    {
        choice->spent = 1;
        return 0;
    }
    return runner->pass->door->active_count < TASK_RUNNER_SLICE_READS_MAX;
}

/* The place of the task whose turn it is, or NULL. In turn, the head, once a pass; else
 * the oldest that is ready and may, of the kinds that were not refused, whichever sort of
 * task it is. */
static inline struct TaskReady*
task_runner_next(
    struct TaskRunnerChoice* choice,
    int turns)
{
    struct TaskRunner* const runner = choice->runner;
    struct ToriRS_TaskQueue* const queue = runner->queue;
    uint64_t const skip = choice->timed ? (uint64_t)runner->pass->slice.refused << 1 : 0u;
    struct TaskReady* place;
    struct TaskReady* sealed = NULL;

    choice->sealed = 0;
    if( !runner->parallel )
        return turns == 0 && queue->head && !queue->head->parked ? &queue->head->ready : NULL;
    choice->over = -1;
    if( queue->ready.rows[TASK_READY_WAITED].oldest || runner->waited_only )
    {
        place = TaskReadyList_Next(
            &queue->ready, ~((uint64_t)1 << TASK_READY_WAITED), task_runner_may, choice);
        if( place || runner->waited_only )
            return place;
    }
    place = TaskReadyList_Next(&queue->ready, skip, task_runner_may, choice);
    if( queue->sealed && !runner->only )
        sealed = TaskReadyList_Next(queue->sealed, skip, task_runner_may, choice);
    choice->sealed = sealed && (!place || sealed->age < place->age);
    return choice->sealed ? sealed : place;
}

/* Those that were waited for and are no more go back to their rows: the main queue has
 * gone on. */
static inline void
task_runner_waited_no_more(struct ToriRS_TaskQueue* queue)
{
    struct TaskReady* place = queue->ready.rows[TASK_READY_WAITED].oldest;

    while( place )
    {
        struct TaskReady* const next = place->next;

        ToriRS_TaskQueue_Ready(queue, TASK_READY_OF(place, struct ToriRS_Task, ready));
        place = next;
    }
}

/* Is a task ready that goes on with a unit of a kind that was refused? */
static inline int
task_runner_kind_waits(struct TaskRunner const* runner)
{
    for( int kind = 0; kind < LEDGER_KIND_COUNT; kind++ )
        if( (runner->pass->slice.refused >> kind & 1u) &&
            (runner->queue->ready.rows[ToriRS_ReadyRow(kind)].oldest ||
             (runner->queue->sealed && runner->queue->sealed->rows[ToriRS_ReadyRow(kind)].oldest)) )
            return 1;
    return 0;
}

/* A turn of a sealed task, whose turn it is. */
static inline void
task_runner_sealed_turn(
    struct TaskRunnerChoice* choice,
    struct TaskReady* place,
    int owed)
{
    struct TaskRunner* const runner = choice->runner;
    struct ToriRS_Slice* const slice = &runner->pass->slice;
    int refused = 0;

    TaskReadyList_Turn(runner->queue->sealed, place);
    LongFrame_TaskBegin("Sealed");
    if( runner->queue->sealed_turn(runner->queue->sealed_user, place, slice, owed, &refused) ==
            TORIRS_STEP_MORE &&
        refused )
    {
        place->spent_pump = runner->pump;
        choice->waits_for_pump = 1;
        choice->spent |= slice->spent;
    }
    LongFrame_TaskEnd();
    if( slice->ledger )
        Ledger_Done(slice->ledger);
}

/*
 * One pass: land what has arrived, run every task that can run, send what
 * they asked for.
 *
 * IN TURN (the main queue) a pass is one task, the head: while it waits, nothing
 * behind it may overtake it, and what it raised behind itself -- the main queue's
 * client scripts (RS_CS2_RunNextRaised) -- runs before the task that was posted after
 * it.
 *
 * EVERY OTHER QUEUE HAS ONE RULE: the oldest task that is ready, until it waits, ends
 * or is refused; and then the oldest again, whatever the last one woke. So a chain
 * stays a chain, and a fan-out's reads go out together with those of whoever it woke.
 * Before all go those that the main queue waits for (task_trigger.h), and no unit of
 * them is asked for. One that gave way of its own accord has no second turn in the
 * pass. The sealed tasks
 * that are ready on this thread have their turns among the later queue's, by the same
 * rule.
 *
 * A task that awaits another (TASK_AWAIT_TASK) runs its child inline, in its own
 * turn. A task that waits for a frame ends the pass: the point of the request is that
 * this frame reaches the screen, and stepping other tasks past it would publish
 * their work on it too. The reads queued so far still go out.
 *
 * With a deadline (TaskRunner_StepUntil: the later queue's alone) a turn
 * goes on for as long as the units the task names fit (ToriRS_TaskQueue_RunTurn).
 * A refusal is the kind's: no other task's unit of it is asked for in this pump, and
 * the tasks of other kinds go on. The pump guarantee is kept: a task that has not had
 * its turn this pump gets one whatever the clock says, and one unit in it -- except in
 * a pass that is the frame ledger's, where every unit is asked for and one that never
 * fits is the ledger's to let through. Only tasks that HAVE had their turn are passed
 * over once the slice is up, or once the pass has queued TASK_RUNNER_SLICE_READS_MAX
 * reads. A pass with no deadline, which is every pass of the main and the load
 * queue, reads no clock for any of this.
 */
static inline enum TaskRunnerStat
TaskRunner_Step(struct TaskRunner* runner)
{
    struct TaskRunnerChoice choice = { .runner = runner };
    struct TaskReady* place;
    int turns = 0;
    int ran = 0;
    int render = 0;
    struct TaskProfPass prof;

    assert(runner);
    assert(runner->queue);
    assert(runner->pass);
    /* What lands reads nothing itself: it has the assets table do so. */
    assert(runner->px || runner->role == TASK_RUNNER_ROLE_LANDING);
    choice.timed = runner->pass->slice.deadline_us != 0;
    TaskProf_PassBegin(runner, &prof, choice.timed);
    runner->passes++;
    TaskRunnerTelemetry_Pass(&runner->telemetry);
    LongFrame_TaskChainBreak();

    if( runner->px )
        Platform_IO_Pump(runner->px);
    ToriRS_IO_Settle(runner->pass->door);

    task_runner_waited_no_more(runner->queue);
    runner->stepping++;
    while( !render && (place = task_runner_next(&choice, turns)) )
    {
        struct ToriRS_Task* task;
        struct TaskRunnerTaskTelemetry* row;
        int const had_turn = place->turn == runner->pump;
        int const waited = place->row == TASK_READY_WAITED && !choice.sealed;
        int const sliced = runner->pass->slice.sliced;
        int owed = choice.timed && !had_turn && !runner->pass->slice.ledger;
        enum ToriRS_TaskStep step;

        turns++;
        place->turn = runner->pump;
        if( choice.sealed )
        {
            runner->tasks_run++;
            ran = 1;
            task_runner_sealed_turn(&choice, place, owed);
            continue;
        }
        task = TASK_READY_OF(place, struct ToriRS_Task, ready);
        /* No unit of it is asked for. */
        if( waited )
            runner->pass->slice.sliced = 0;
        if( task->unit.amount > 0 && task->unit.kind != LEDGER_NO_KIND )
        {
            /* The unit it was refused last time. */
            if( !owed && !ToriRS_SliceFits(&runner->pass->slice, task->unit.kind, task->unit.amount) )
            {
                task_runner_refused(runner, task);
                choice.waits_for_pump = 1;
                continue;
            }
            owed = 0;
        }

        runner->tasks_run++;
        row = TaskRunnerTelemetry_Run(&runner->telemetry, task);
        TaskProf_StepBegin(runner, &prof, task);
        LongFrame_TaskBegin(task->name);
        step = ToriRS_TaskQueue_RunTurn(runner->queue, runner->pass, task, owed);
        runner->pass->slice.sliced = sliced;
        LongFrame_TaskEnd();
        TaskProf_StepEnd(runner, &prof, task, step);
        if( runner->pass->slice.ledger )
            Ledger_Done(runner->pass->slice.ledger);
        if( step == TORIRS_STEP_DONE )
        {
            ran = 1;
            continue;
        }

        TaskRunnerTelemetry_Yielded(row, task);
        task_runner_check_park(runner, task);
        if( step == TORIRS_STEP_WAIT && task->parked && task->park.kind == TORIRS_TASK_WAIT_FRAME )
            render = 1;
        else
            ran = 1;
        if( step == TORIRS_STEP_MORE )
        {
            place->gave_way = runner->passes;
            ToriRS_TaskQueue_Ready(runner->queue, task);
            if( task->unit.amount > 0 )
                task_runner_refused(runner, task);
            /* The pass is spent only if the slice is; a unit refused by the
             * ledger does not end the round for the others. */
            choice.spent |= task->unit.amount > 0 && runner->pass->slice.spent;
        }
    }
    runner->stepping--;
    choice.waits_for_pump |= choice.timed && task_runner_kind_waits(runner);
    LongFrame_TaskChainBreak();
    TaskProf_PassEnd(runner);

    TaskRunnerTelemetry_PassEnd(
        &runner->telemetry, runner->pass->door->active_count, ran, !ToriRS_TaskQueue_Empty(runner->queue));
    TaskProf_ReadsSent(runner, runner->pass->door->active_count);
    if( runner->px )
        Platform_IO_Process(runner->px, runner->pass->door);
    ToriRS_IO_Sent(runner->pass->door);

    runner->progressed = ran;
    if( render )
        return TASK_RUNNER_RENDER;
    if( ToriRS_TaskQueue_Empty(runner->queue) )
        return TASK_RUNNER_IDLE;
    if( choice.spent )
    {
        /* The later queue's alone (TaskRunner_StepUntil). */
        assert(TaskRunner_RoleSliced(runner->role));
        return TASK_RUNNER_SPENT;
    }
    if( ran )
        return TASK_RUNNER_PROGRESSED;
    /* Nothing ran but what waits for the next pump: this pump is done. */
    if( choice.waits_for_pump )
    {
        assert(runner->role != TASK_RUNNER_ROLE_LOAD);
        return TASK_RUNNER_SPENT;
    }
    /* A queue that is not empty and in which nothing ran: what is not parked is not for
     * this pass. */
    return TASK_RUNNER_WAITING;
}

/*
 * Run `task` to its end on no queue, against `px`, and free it: a save written at
 * exit, when the queues may hold tasks that will never end. For a task whose only
 * waits are for reads the platform answers before Process returns; one that still
 * waits after a few is freed where it is.
 */
static inline void
TaskRunner_RunAlone(
    Platform_IO* px,
    struct ToriRS_Task* task)
{
    struct ToriRS_Pass* const pass = ToriRS_Pass_New();
    int guard = 0;

    assert(px);
    assert(task);
    while( task_step(task, pass) != TORIRS_STEP_DONE && guard++ < 8 )
    {
        Platform_IO_Process(px, pass->door);
        ToriRS_IO_Sent(pass->door);
    }
    task_free(task);
    ToriRS_Pass_Free(pass);
}

static inline char const*
TaskRunner_StatName(enum TaskRunnerStat stat)
{
    if( stat == TASK_RUNNER_IDLE )
        return "idle";
    if( stat == TASK_RUNNER_PROGRESSED )
        return "progressed";
    if( stat == TASK_RUNNER_WAITING )
        return "waiting";
    if( stat == TASK_RUNNER_RENDER )
        return "render";
    return "spent";
}

/* Is the head of this (FIFO) queue parked on a trigger, a count or a
 * cycle -- waiting on another queue's work, not on its own read? The main
 * queue's drain steps the load queue for such a head (App_MainQueueDrain). */
static inline int
TaskRunner_HeadParked(struct TaskRunner const* runner)
{
    assert(runner);
    assert(runner->queue);
    return runner->queue->head && runner->queue->head->parked &&
           runner->queue->head->park.kind != TORIRS_TASK_WAIT_READ;
}

/*
 * WHAT IS PARKED ON WHAT. One line per task on this queue that waits --
 * on its read, or parked -- with its chain down to the read, the count, the
 * cycle or the running owner it bottoms out in (ToriRS_TaskChainFormat).
 * Returns how many it printed.
 */
static inline int
TaskRunner_PrintParked(
    struct TaskRunner const* runner,
    FILE* out)
{
    struct ToriRS_Task const* task;
    int n = 0;

    assert(runner);
    assert(runner->queue);
    assert(out);
    for( task = runner->queue->head; task; task = task->next )
    {
        char chain[512];

        if( !task->parked )
            continue;
        (void)ToriRS_TaskChainFormat(task, chain, sizeof(chain));
        fprintf(out, "queue_contract: parked %s: %s\n", TaskRunner_RoleName(runner->role), chain);
        n++;
    }
    return n;
}

/* The runner of `runners` whose queue holds `task`, or NULL (run inline). */
static inline struct TaskRunner const*
task_tree_runner_of(
    struct ToriRS_Task const* task,
    struct TaskRunner const* const* runners,
    int runner_count)
{
    for( int i = 0; i < runner_count; i++ )
        if( task->queue && task->queue == runners[i]->queue )
            return runners[i];
    return NULL;
}

/* One node of TaskRunner_PrintTree and, depth first, what it awaits. */
static inline void
task_tree_print_node(
    struct ToriRS_Task const* task,
    int depth,
    struct TaskRunner const* const* runners,
    int runner_count,
    FILE* out,
    int* lines)
{
    struct TaskRunner const* on;
    char chain[512];

    if( *lines >= 256 )
        return;
    (*lines)++;
    if( depth >= 24 )
    {
        fprintf(out, "queue_contract: tree %*s... (deeper)\n", depth * 2, "");
        return;
    }
    on = task_tree_runner_of(task, runners, runner_count);
    chain[0] = '\0';
    if( task->parked )
        (void)ToriRS_TaskChainFormat(task, chain, sizeof(chain));
    fprintf(
        out,
        "queue_contract: tree %*s%s [%s] %s%s\n",
        depth * 2,
        "",
        task->name[0] ? task->name : "(unnamed)",
        task->inline_parent && !task->queue ? "inline" : on ? TaskRunner_RoleName(on->role) : "?",
        task->parked ? "parked: " : task->inline_child ? "awaits inline" : "ready",
        chain);
    if( task->inline_child )
        task_tree_print_node(task->inline_child, depth + 1, runners, runner_count, out, lines);
    /* Every queue, per node: the stall report only, never a frame. */
    for( int i = 0; i < runner_count; i++ )
        for( struct ToriRS_Task const* t = runners[i]->queue->head; t; t = t->next )
            if( t->join_parent == task )
                task_tree_print_node(t, depth + 1, runners, runner_count, out, lines);
}

/*
 * WHO AWAITS WHOM under the head of `main_queue`: the head, the child it runs
 * inline (ToriRS_Task::inline_child), and every task counted on it
 * (ToriRS_Task::join_parent) wherever it is queued -- `main_queue` and the
 * `runner_count` runners in `runners` are searched -- each with the queue it
 * is on and what it waits on (a read, or the park chain down to what it
 * bottoms out in), depth first. A withheld frame's cause is the head's tree.
 * A diagnostic: walks every queue per node, so only for the stall report
 * (App_QueueParkedPrint). Returns how many lines it printed (0: no head).
 */
static inline int
TaskRunner_PrintTree(
    struct TaskRunner const* main_queue,
    struct TaskRunner const* const* runners,
    int runner_count,
    FILE* out)
{
    struct TaskRunner const* all[8];
    int n = 0;
    int lines = 0;

    assert(main_queue);
    assert(main_queue->queue);
    assert(runners || runner_count == 0);
    assert(runner_count >= 0);
    assert(runner_count < 8);
    assert(out);
    if( !main_queue->queue->head )
        return 0;
    all[n++] = main_queue;
    for( int i = 0; i < runner_count; i++ )
        all[n++] = runners[i];
    task_tree_print_node(main_queue->queue->head, 0, all, n, out, &lines);
    return lines;
}

/*
 * End a pump and check the pump guarantee on what it left. `why` names what
 * ended it (a TaskRunner_StatName, or the owner's word). Returns how many
 * tasks were left in breach.
 *
 * On the load and the later queue no task that can run may be left
 * without a turn this pump; on the load queue every task left must also
 * be DONE OR PARKED: waiting on its read, or parked on a
 * trigger, a count or a cycle. Under TORIRS_QUEUE_CONTRACT_TRACE the parked
 * tasks are named with their kinds (2: each with its whole chain); under
 * TORIRS_QUEUE_CONTRACT_STRICT a task parked on a chain that cannot end --
 * a trigger nobody primed, a count already at zero -- aborts with the chain.
 * The main queue is a FIFO pumped until its head waits, and is not checked
 * here.
 */
static inline int
TaskRunner_PumpEnd(
    struct TaskRunner* runner,
    char const* why)
{
    struct ToriRS_Task const* task;
    int breaches = 0;
    int pending = 0;
    int parked = 0;
    char names[256];
    int names_len = 0;

    assert(runner);
    assert(runner->queue);
    assert(runner->in_pump);
    runner->in_pump = 0;
    runner->pump_end = why;
    names[0] = '\0';
    if( runner->role != TASK_RUNNER_ROLE_LOAD && runner->role != TASK_RUNNER_ROLE_LATER )
        return 0;
    /* TORIRS_SERIAL_ASSETS makes the load queue a FIFO for debugging
     * (app.c): the tasks behind a waiting head are held on purpose, so the
     * guarantee is not checked while it is on. */
    if( !runner->parallel )
        return 0;
#ifndef NDEBUG
    for( task = runner->queue->head; task; task = task->next )
        assert(task->ready.listed == !task->parked);
#endif
    if( TaskRunner_ContractStrict() || TaskRunner_ContractTrace() >= 1 )
        for( task = runner->queue->head; task; task = task->next )
        {
            if( !task->parked )
                continue;
            if( task->park.kind == TORIRS_TASK_WAIT_READ )
            {
                pending++;
                continue;
            }
            if( TaskRunner_ContractStrict() )
            {
                char chain[512];
                int end = ToriRS_TaskChainFormat(task, chain, sizeof(chain));
                if( end == TORIRS_CHAIN_UNSOUND )
                {
                    char line[640];
                    snprintf(line, sizeof(line), "a parked task can never be woken: %s", chain);
                    TaskRunner_ContractBreach(line);
                }
            }
            parked++;
            if( names_len < (int)sizeof(names) - 48 )
                names_len += snprintf(
                    names + names_len,
                    sizeof(names) - (size_t)names_len,
                    " %s[%s]",
                    task->name[0] ? task->name : "(unnamed)",
                    ToriRS_TaskWaitName(task->park.kind));
        }
    for( task = ToriRS_TaskQueue_EachReady(runner->queue, NULL); task;
         task = ToriRS_TaskQueue_EachReady(runner->queue, task) )
    {
        if( task_runner_owes(runner, &task->ready) )
        {
            char line[160];
            snprintf(
                line,
                sizeof(line),
                "%s pump %u (%s) left %s unstepped while it could run",
                TaskRunner_RoleName(runner->role),
                (unsigned)runner->pump,
                why ? why : "?",
                task->name[0] ? task->name : "(unnamed)");
            TaskRunner_ContractBreach(line);
            assert(task->ready.turn == runner->pump);
            breaches++;
            continue;
        }
        if( runner->role != TASK_RUNNER_ROLE_LOAD )
            continue;
        {
            char line[160];
            snprintf(
                line,
                sizeof(line),
                "load-queue pump %u (%s) ended with %s still able to run (neither waiting on a read "
                "nor parked)",
                (unsigned)runner->pump,
                why ? why : "?",
                task->name[0] ? task->name : "(unnamed)");
            TaskRunner_ContractBreach(line);
            assert(task->parked);
            breaches++;
        }
    }
    if( TaskRunner_ContractTrace() >= 2 || (TaskRunner_ContractTrace() >= 1 && (parked > 0 || breaches > 0)) )
    {
        TORI_TELEM_LINE(QUEUE_CONTRACT,
            "queue_contract: trace %s pump %u ended %s: %d waiting on a read, %d parked%s%s\n",
            TaskRunner_RoleName(runner->role),
            (unsigned)runner->pump,
            why ? why : "?",
            pending,
            parked,
            parked ? ":" : "",
            names);
        if( TaskRunner_ContractTrace() >= 2 )
            (void)TaskRunner_PrintParked(runner, stderr);
    }
    return breaches;
}

/*
 * One pass that stops when the queue's clock reaches `deadline_us` (0: no
 * deadline, an ordinary TaskRunner_Step), or when it has queued
 * TASK_RUNNER_SLICE_READS_MAX reads. Needs a clock (TaskRunner_SetClock).
 *
 * The deadline lives for this pass only, so a queue that is also stepped
 * plainly elsewhere is never left with one. A timed pass outside any pump is
 * a pump of its own (unchecked): every task in it gets its turn.
 */
static inline enum TaskRunnerStat
TaskRunner_StepUntil(
    struct TaskRunner* runner,
    uint64_t deadline_us)
{
    enum TaskRunnerStat stat;
    int lone;

    assert(runner);
    assert(runner->pass);
    assert(deadline_us == 0 || runner->pass->slice.now_us);
    /* The main and the load queue are drained, never given a deadline (app_work.h). */
    if( deadline_us != 0 && (runner->role == TASK_RUNNER_ROLE_LOAD || runner->role == TASK_RUNNER_ROLE_MAIN) )
    {
        TaskRunner_ContractBreach("a queue that is drained was given a deadline: only the later queue is sliced");
        assert(runner->role != TASK_RUNNER_ROLE_LOAD);
        assert(runner->role != TASK_RUNNER_ROLE_MAIN);
    }
    assert(deadline_us == 0 || runner->parallel);
    lone = deadline_us != 0 && !runner->in_pump;
    if( lone )
        TaskRunner_PumpBegin(runner);
    runner->pass->slice.deadline_us = deadline_us;
    runner->pass->slice.spent = 0;
    /* THE ONE PLACE a slice is made one in which a unit may not fit: only on
     * the later queue (and a role-less test runner). */
    runner->pass->slice.sliced = TaskRunner_RoleSliced(runner->role);
    runner->pass->slice.ledger = deadline_us != 0 && runner->pass->slice.sliced ? runner->ledger : NULL;
    stat = TaskRunner_Step(runner);
    runner->pass->slice.ledger = NULL;
    runner->pass->slice.deadline_us = 0;
    runner->pass->slice.spent = 0;
    runner->pass->slice.sliced = 0;
    if( lone )
        runner->in_pump = 0;
    return stat;
}

/*
 * Give a queue time: ONE PUMP of it. Every task that can run gets a turn
 * (the first pass runs each one whatever the clock says); then it is stepped
 * until `deadline_us` passes or it has nothing more it can do now. The way
 * the later queue is run -- "until the frame deadline", and again next
 * time there is time -- and it keeps its guarantee even when that overruns
 * the frame: the owner's rule is that the later queue always makes some
 * progress, deadline or not.
 *
 * The later queue's pump (a role-less test runner's too); never the main
 * or the load queue's.
 *
 * Stops on IDLE, SPENT and WAITING (every task left is parked: the answers
 * come between turns, or another queue has to move); keeps going on
 * PROGRESSED while time
 * remains. With `deadline_us` 0 it has no limit and runs to one of those
 * answers. The pump is checked when it ends
 * (TaskRunner_PumpEnd).
 */
static inline enum TaskRunnerStat
TaskRunner_RunUntil(
    struct TaskRunner* runner,
    uint64_t deadline_us)
{
    enum TaskRunnerStat stat;

    assert(runner);
    assert(TaskRunner_RoleSliced(runner->role));
    TaskRunner_PumpBegin(runner);
    for( ;; )
    {
        stat = TaskRunner_StepUntil(runner, deadline_us);
        if( deadline_us != 0 && (stat == TASK_RUNNER_PROGRESSED || stat == TASK_RUNNER_WAITING) &&
            (runner->ledger ? Ledger_Over(runner->ledger) : TaskRunner_Now(runner) >= deadline_us) )
        {
            stat = stat == TASK_RUNNER_WAITING ? stat : TASK_RUNNER_SPENT;
            break;
        }
        if( stat == TASK_RUNNER_PROGRESSED )
            continue;
        /* Every task parked, time left: the owner moves what they wait on
         * (TaskRunner::idle), and the pump goes on with what that readied. */
        if( stat == TASK_RUNNER_WAITING && runner->idle && runner->idle(runner->idle_ud) )
        {
            /* As many rounds as there are loads one after another; but each has made a
             * task ready, so the next pass runs one. */
            assert(TaskRunner_HasReady(runner) && "what an idle round moved has made no task ready");
            continue;
        }
        break;
    }
    /* The slice is up, but a task that was woken since -- by what the pass's reads
     * brought -- has not had its turn this pump: it gets one, whatever the clock says
     * (guarantee 1). A timed pass runs only the tasks still owed theirs. */
    if( stat == TASK_RUNNER_SPENT )
    {
        while( TaskRunner_HasReadyWithoutTurn(runner) )
        {
            enum TaskRunnerStat more = TaskRunner_StepUntil(runner, deadline_us);
            if( more == TASK_RUNNER_IDLE || more == TASK_RUNNER_WAITING )
            {
                stat = more;
                break;
            }
        }
    }
    (void)TaskRunner_PumpEnd(runner, TaskRunner_StatName(stat));
    return stat;
}

/*
 * The first turn of each task that has had none: it asks for what it needs, and none
 * goes further, also where all of it is here (ToriRS_Slice::closed). So a change that a
 * packet leaves asks in the turn that made it, and lands between two
 * (TaskRunner_Land). The landing queue's. How many there were.
 */
static inline int
TaskRunner_RunNew(struct TaskRunner* runner)
{
    long const before = runner->tasks_run;

    assert(runner);
    assert(runner->pass);
    assert(!runner->stepping);
    if( !runner->opens_owner.kind )
    {
        ToriRS_Trigger_Init(&runner->opens, "the next landing");
        ToriRS_TriggerOwner_Init(&runner->opens_owner, TORIRS_OWNER_JOB, "the turn under way");
    }
    if( !ToriRS_Trigger_Primed(&runner->opens) )
        ToriRS_Trigger_Prime(&runner->opens, &runner->opens_owner);
    TaskRunner_PumpBegin(runner);
    runner->pass->slice.closed = &runner->opens;
    (void)TaskRunner_Step(runner);
    runner->pass->slice.closed = NULL;
    runner->in_pump = 0;
    return (int)(runner->tasks_run - before);
}

/* Between two turns: a pump of the landing queue (TaskRunner_RunUntil), in which what is
 * ready lands, in the order it was started. */
static inline enum TaskRunnerStat
TaskRunner_Land(
    struct TaskRunner* runner,
    uint64_t deadline_us)
{
    assert(runner);
    if( ToriRS_Trigger_Primed(&runner->opens) )
        ToriRS_Trigger_Fire(&runner->opens);
    return TaskRunner_RunUntil(runner, deadline_us);
}

/*
 * Of what is ready to land, only what `only` accepts, with no limit, until none of it can
 * go on: it waits for reads, or for the load queue's tasks, which the caller pumps between
 * two calls. The rest stays ready for TaskRunner_Land. Whether any ran. Not a pump.
 */
static inline int
TaskRunner_LandOnly(
    struct TaskRunner* runner,
    int (*only)(
        void* ud,
        struct ToriRS_Task const* task),
    void* only_ud)
{
    int ran = 0;

    assert(runner);
    assert(only);
    assert(!runner->only);
    assert(!runner->in_pump);
    if( ToriRS_Trigger_Primed(&runner->opens) )
        ToriRS_Trigger_Fire(&runner->opens);
    runner->only = only;
    runner->only_ud = only_ud;
    do
    {
        (void)TaskRunner_StepUntil(runner, 0);
        ran |= runner->progressed;
    } while( runner->progressed );
    runner->only = NULL;
    runner->only_ud = NULL;
    return ran;
}

/*
 * Run ONE TREE of work on this queue with no limit, and nothing else on the
 * queue: only the tasks `only` accepts are stepped, until `*done` reaches 0
 * or a pass moves none of them (they wait -- on reads, or on another
 * queue's work, which the caller pumps between calls). For an owner
 * finishing its own work now -- the saves, at exit (App_WorkLaterSavesFinish) --
 * without running every other later-queue task unsliced beside it. Not a pump: no pump guarantee is checked, since the rest is
 * passed over on purpose.
 */
static inline enum TaskRunnerStat
TaskRunner_RunTree(
    struct TaskRunner* runner,
    int (*only)(
        void* ud,
        struct ToriRS_Task const* task),
    void* only_ud,
    int const* done)
{
    enum TaskRunnerStat stat = TASK_RUNNER_PROGRESSED;

    assert(runner);
    assert(only);
    assert(done);
    assert(!runner->only);
    runner->only = only;
    runner->only_ud = only_ud;
    while( *done > 0 && stat == TASK_RUNNER_PROGRESSED )
        stat = TaskRunner_StepUntil(runner, 0);
    runner->only = NULL;
    runner->only_ud = NULL;
    return stat;
}

/*
 * What the main queue waits for, of this queue's tasks, with no limit and nothing beside
 * it, until none of them can go on: they wait for reads, or for the load queue's
 * tasks, which the caller pumps between two calls. Whether any ran. Not a pump.
 */
static inline int
TaskRunner_RunWaited(struct TaskRunner* runner)
{
    long const before = runner->passes;
    int ran = 0;

    assert(runner);
    assert(!runner->only);
    assert(!runner->waited_only);
    runner->waited_only = 1;
    do
    {
        (void)TaskRunner_StepUntil(runner, 0);
        ran |= runner->progressed;
    } while( runner->progressed );
    runner->waited_only = 0;
    runner->waited_passes += runner->passes - before;
    return ran;
}

/* Is one of them ready that the main queue waits for? */
static inline struct ToriRS_Task const*
TaskRunner_WaitedReady(struct TaskRunner const* runner)
{
    struct TaskReady* place;

    assert(runner);
    place = runner->queue->ready.rows[TASK_READY_WAITED].oldest;
    while( place && !ToriRS_TaskWaited(TASK_READY_OF(place, struct ToriRS_Task, ready)) )
        place = place->next;
    return place ? TASK_READY_OF(place, struct ToriRS_Task, ready) : NULL;
}

/* Has `task` an answer it has not yet taken up: its read landed since it last
 * ran (TaskRunner_StepLanded)? */
static inline int
task_runner_read_landed(
    void* ud,
    struct ToriRS_Task const* task)
{
    (void)ud;
    assert(task);
    return !task->parked && task->woken_from == TORIRS_TASK_WAIT_READ;
}

/** Does any task on `runner`'s queue hold an answer it has not taken up? */
static inline int
TaskRunner_HasLanded(struct TaskRunner const* runner)
{
    assert(runner);
    assert(runner->queue);
    for( struct ToriRS_Task const* task = ToriRS_TaskQueue_EachReady(runner->queue, NULL); task;
         task = ToriRS_TaskQueue_EachReady(runner->queue, task) )
        if( task_runner_read_landed(NULL, task) )
            return 1;
    return 0;
}

/*
 * ONE PASS over the tasks whose reads have LANDED and nothing else, until
 * `deadline_us`: each takes the step its answer allows (a timed pass outside
 * a pump is a pump of its own, so each gets that one step whatever the
 * clock says), and every other task is passed over as if it waited. For the
 * web's between-frames pump (App_PumpAsync): a later-queue task whose own read
 * came in between two animation frames takes it up then, as the frame's
 * ledger allows, instead of waiting for the next frame. One pass, never a
 * drain.
 */
static inline enum TaskRunnerStat
TaskRunner_StepLanded(
    struct TaskRunner* runner,
    uint64_t deadline_us)
{
    enum TaskRunnerStat stat;

    assert(runner);
    assert(deadline_us != 0);
    assert(!runner->only);
    assert(!runner->in_pump);
    runner->only = task_runner_read_landed;
    runner->only_ud = NULL;
    stat = TaskRunner_StepUntil(runner, deadline_us);
    runner->only = NULL;
    return stat;
}

/*
 * ONE PUMP of a drained queue -- the load queue's, every frame: every
 * task that can run gets a turn, and passes go on until no task is ready
 * (every task done, or parked on its read, a trigger, a count or a cycle).
 * No clock, and no task's request ends it.
 *
 * `step_limit` is a runaway backstop, never a bound a real pump reaches:
 * `*steps` says how many passes ran (`progressed` whether any ran a task),
 * and an owner that sees the limit
 * reached with the queue still progressing aborts (App_PumpAsync). Such a
 * pump is not checked, since the owner is about to say why.
 */
static inline enum TaskRunnerStat
TaskRunner_PumpToStandstill(
    struct TaskRunner* runner,
    int step_limit,
    int* steps)
{
    enum TaskRunnerStat stat;
    int passes = 0;
    int progressed = 0;

    assert(runner);
    assert(step_limit > 0);
    assert(steps);
    TaskRunner_PumpBegin(runner);
    do
    {
        stat = TaskRunner_Step(runner);
        progressed |= runner->progressed;
        passes++;
    } while( stat == TASK_RUNNER_PROGRESSED && passes < step_limit );
    /* Whether ANY pass ran something, as a settle reports it. */
    runner->progressed = progressed;
    *steps = passes;
    if( stat == TASK_RUNNER_PROGRESSED )
        runner->in_pump = 0;
    else
        (void)TaskRunner_PumpEnd(runner, TaskRunner_StatName(stat));
    return stat;
}

/** Blocking drain -- native and tests only.
 *
 * Steps until the queue is empty. A pass that finds reads on the wire steps
 * again, because on the desktop the next pass's Pump is what lands them.
 *
 * Returns with work still queued once every task left is parked on a
 * trigger, a count or a cycle and none has a read out: a single-queue drain
 * cannot move what only another queue (or a clock) fires, and stepping again
 * would run nothing. Callers that must settle such a task step both queues
 * instead -- see App_BootWait.
 *
 * A frame asked for counts as shown: a blocking drain has no frame loop to hand
 * the screen to. */
static inline void
TaskRunner_Drain(struct TaskRunner* runner)
{
    enum TaskRunnerStat stat;

    do
    {
        stat = TaskRunner_Step(runner);
        TaskRunner_RenderShown(runner);
    } while( stat != TASK_RUNNER_IDLE && !(stat == TASK_RUNNER_WAITING && TaskRunner_ReadsOutstanding(runner) == 0) );
}

/** Settle the MAIN queue (a FIFO) as far as it will go on its own.
 *
 * A cooperative task may yield arbitrarily often; a yield is not a frame
 * boundary. So this steps while passes make progress, and stops for exactly
 * the reasons a pass cannot continue: the queue is empty (IDLE), its head is
 * parked (WAITING: on its read, or on another queue's work), or its head
 * asked for this frame to be seen (RENDER). Callers retain the last settled
 * frame on anything but IDLE and resume on the next host turn.
 * `runner->progressed` reports whether ANY pass of this call ran something,
 * for a caller interleaving two queues.
 *
 * One queue only: a head parked on the load queue's work is the App's
 * drain to resolve (App_MainQueueDrain steps the load queue for it and calls
 * this again). It is not a pump of the load queue, and never stepped on
 * one: an overlapping queue is drained to a standstill
 * (TaskRunner_PumpToStandstill) and keeps no order a settle could wait for. */
static inline enum TaskRunnerStat
TaskRunner_SettleFrame(struct TaskRunner* runner)
{
    enum TaskRunnerStat stat;
    int progressed = 0;

    assert(runner);
    assert(!runner->parallel);
    for( ;; )
    {
        stat = TaskRunner_Step(runner);
        progressed |= runner->progressed;
        if( stat != TASK_RUNNER_PROGRESSED )
            break;
    }
    runner->progressed = progressed;
    return stat;
}

#endif
