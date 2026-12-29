#ifndef SRC_APP_WORK_APP_WORK_INTERNAL_H
#define SRC_APP_WORK_APP_WORK_INTERNAL_H

/*
 * The queues, for the App layer's own units; the rule and what the rest of the client calls are in
 * app/work/app_work.h. Included through app/app_internal.h.
 */

#include "app/work/app_work.h"
#include "game/settle_gate.h"

struct AppConfig;
struct RS_Continuation;
struct ToriRS_IOItem;

/* ---- app_work_init.c ---- */

/* The four queues, at App_Init, before anything loads through them. */
void
app_work_init(struct App* app);
/* At App_Shutdown, the later queue first. */
void
app_work_free(struct App* app);
/* The later queue's lifetime: made beside the main
 * queue at init, with its clock; freed with the other
 * queues, a pending job cancelled first. */
void
app_later_queue_init(struct App* app);
void
app_later_queue_free(struct App* app);
/* The clock of every queue and of the ledger; `ud` is the App. */
uint64_t
app_runner_clock(void* ud);

/* ---- app_main_queue.c, app_waited.c ---- */

/* App_RunOnce shows no new picture, and `why`. Returns 0. */
int
app_frame_withheld(
    struct App* app,
    enum SettleGateWithhold why);

/* What the main queue waits for (app_waited.c): the hooks, once the queues and the
 * assets table are made. */
void
app_waited_init(struct App* app);

/* After the drain: a later-queue task that the main head waits for and that can go on is a
 * contract breach. */
void
app_waited_check(struct App const* app);

/* ---- app_load_queue.c ---- */

/* One pump of the load queue, to a standstill. */
enum TaskRunnerStat
app_load_queue_pump(
    struct App* app,
    int booting,
    int* steps_out,
    int* progressed);
/* A pump that ran `steps` passes and is not at a standstill: ends the client. */
void
app_pump_backstop(
    char const* queue,
    int steps,
    int booting);
/* One pass of it, under the main queue's parked head. */
void
app_load_queue_step(struct App* app);
/* A frame's reads: what they may take is given, and reported. */
void
app_io_window_open(struct App* app);
void
app_io_window_close(
    struct App* app,
    char const* what);
/* The frame budget's hold filter (Platform_IO_SetHoldFilter):
 * 0 for a SEQUENCE load's read, which is never held. */
int
app_io_may_hold(
    void* ud,
    struct ToriRS_IOItem const* item);

/* When a group of the cache is to be unpacked (TaskWorkers_SetPatience).
 * `ud` is the App. */
int
app_unpack_when(
    void* ud,
    struct ToriRS_Task const* task);

/* ---- app_later_queue.c ---- */

/* One pump of the later queue: the ledger's, or up to `deadline_us` in a
 * frame-locked run. */
void
App_LaterQueueRun(
    struct App* app,
    uint64_t deadline_us);

/* A slice that never ends: app_later_queue.c. */
#define APP_LATER_QUEUE_DEADLINE_NEVER UINT64_MAX
/* The deadline a later-queue pass of `slice_us` gets from now: the slice on
 * the later queue's clock, or, in a frame-locked run, a deadline that
 * never passes (APP_LATER_QUEUE_DEADLINE_NEVER). */
uint64_t
app_later_queue_deadline(
    struct App* app,
    uint64_t slice_us);

/* The frame's LATER-QUEUE PASS (app_later_queue_slice):
 * ONE pump of the later queue up to `deadline_us`; when every task in it
 * is parked with time left, the load queue is pumped for the loads they
 * asked for and the same pump goes on while the slice lasts. */
void
app_later_queue_pass(
    struct App* app,
    uint64_t deadline_us);

/* All that can be done of the later queue, with no worker and no ledger, and the
 * loads it asks for: App_WorldStreamFinish's makers. */
void
app_later_queue_run_all(struct App* app);
/* The queue's pump for a frame, `before_picture` or after it. */
void
app_later_queue_slice(
    struct App* app,
    int before_picture);
#if defined(TORIRS_PLATFORM_WEB)
void
app_later_queue_step_landed(struct App* app);
#endif
/* At exit (App_Shutdown): run the later work that is not a continuation
 * -- saves, writes, delivered reads -- with what it awaits, to its end; the
 * rest of the later queue is left to the teardown. */
void
App_WorkLaterSavesFinish(struct App* app);

/* ---- app_landing_queue.c ---- */

/* One of the four; for a fixture that makes its queues itself. */
void
app_landing_queue_init(struct App* app);
/* Accepts one that was freed. */
void
app_landing_queue_free(struct App* app);

/** The turn is over: what it started asks for what it needs. */
void
App_ContinuationsAsk(struct App* app);

/** The turn is over and its interface is about to be drawn: every row asks, and what is
 *  ready of those the interface draws (RS_ContinuationDef::interface_draws) lands, with no
 *  limit. The rest, the world's, is drawn from the scene as it is once App_RunOnce has
 *  ended, and lands by then as the ledger lets it. */
void
App_ContinuationsLandDrawn(struct App* app);

/** What is ready lands, as far as the frame's ledger lets it; the loads a step
 *  asked for are run, and what they readied goes on. Between turns only. */
void
App_ContinuationsLand(struct App* app);

/** The same with no limit: for a caller that has no frames. */
void
App_ContinuationsLandAll(struct App* app);

/* ---- app_after_picture.c, app_frame_room.c, app_priced_run.c ---- */

/* The sliced work at the end of App_RunOnce, before the picture: the small
 * kinds, as the frame's ledger allows; in a frame-locked run
 * (App_FrameLocked) all of it, without limit. */
void
app_slice_early(struct App* app);

/* All the sliced work there is, now (a frame-locked run). */
void
app_slice_all(struct App* app);

/* The frame's ledger, made with the queues (app_later_queue_init). */
void
app_slice_init(struct App* app);
void
app_slice_report(struct App const* app);
/* A frame-locked run that slices its work: app_priced_run.c. The clock the sliced work is given time by. */
uint64_t
app_slice_clock_us(struct App const* app);

/* After the ledger. */
void
app_priced_init(struct App* app);

/* Is this frame's time counted? Then when it begins. */
int
app_priced_frame(struct App const* app);

uint64_t
app_priced_frame_open(struct App* app);

void
app_priced_report(struct App const* app);

/* ---- app_work_left.c, app_workers.c ---- */

extern uint32_t g_wakes_at_pump;
/* Is there a change to land that the client will move by itself: ready, or waiting for a
 * load, a task, its turn or a rebuild under way? Not one that waits for a cycle or for
 * the server. */
int
App_LandingWaitsOnWork(struct App const* app);
/* Is a task left on the load queue waiting on WORK -- its read, a load,
 * a join, a trigger -- rather than only on game time? A task parked on a
 * CYCLE waits for the logic tick, not for loading, and is not pending work
 * for App_AsyncPending. */
int
app_load_queue_waits_on_work(struct App const* app);

/** App_Init, once there is a provider: the thread and its senders. */
void
app_workers_init(
    struct App* app,
    struct AppConfig const* cfg);

/* ---- app_work_checks.c ---- */

/* What is stepping a queue now: the script settle, the
 * logic ticks and the load-queue pump name themselves for their span, and a
 * later-queue pass entered inside one is a contract breach. Enter returns the
 * previous site; Leave restores it. */
char const*
App_QueueSiteEnter(char const* site);
void
App_QueueSiteLeave(char const* previous);
/* The site stepping a queue now, or NULL outside every one. */
char const*
App_QueueSiteNow(void);
extern char const* g_app_queue_site;
/* `owner` 1: a job's owner finishing its own job. */
void
app_later_queue_entry_check(
    struct App* app,
    int owner);
extern int g_app_run_once_depth;

/* What one later-queue job was given while it was pending. */
struct AppJobTally
{
    int frames;
    int committed;
    int floor_slices;
    int slack_slices;
    int in_floor;
};
extern struct AppJobTally g_job_tally;

/* What the frame side of the contract did since the last report. */
struct AppContractTally
{
    int withheld[SETTLE_GATE_WITHHOLD_COUNT];
    int pumps;
    int pumps_between;
    int pumps_waiting;
    int floor_pumps;
    /* The between-frames pumps' passes of the other two queues: the main
     * queue's head going on, and the later queue's that it did not wait for, which
     * must stay 0 (TaskRunner_CheckBetweenFramesExit). */
    long between_main_passes;
    long between_later_passes;
};
extern struct AppContractTally g_contract_tally;
/* TORIRS_QUEUE_CONTRACT_TRACE's tally of floor pumps that had work
 * (App_QueueContractTraceLine). */
void
app_contract_note_later_pump(void);

/* Say, under TORIRS_FRAME_LATCH=1, what is holding the frame; NULL: nothing. */
void
app_frame_latch_note(
    struct App* app,
    char const* reason);
int
app_frame_latch_on(void);

void
app_task_order_begin(struct App* app);
/* The frame's later-queue pass, for TORIRS_TASKQ_STATS: how long it ran, and past its deadline. */
extern uint64_t g_stats_floor_us;
extern uint64_t g_stats_floor_over_us;
void
app_taskq_stats_frame(
    struct App* app,
    uint64_t frame_us);
/* TORIRS_TASKQ_STATS=<file> in a TASK_PROFILING build: one row
 * per continuation as it is released, with the frame it was detached on and
 * the frame it ended on. Nothing in a build without the switch. */
void
app_taskq_stats_continuation(
    struct App const* app,
    struct RS_Continuation const* cont);

/* TORIRS_TASKQ_STATS: one E row (`what` happened to a `name`, with a value),
 * stamped with the frame and the client cycle. Nothing without the switch. */
void
app_taskq_stats_event(
    struct App const* app,
    char const* what,
    char const* name,
    int value);

#endif
