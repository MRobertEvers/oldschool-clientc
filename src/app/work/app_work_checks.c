/*
 * THE RULE'S CHECKS while the client runs, and what the queues can be asked to report:
 * TORIRS_QUEUE_CONTRACT_*, TORIRS_FRAME_LATCH, TORIRS_TASKQ_STATS, TORIRS_TASK_ORDER.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "coop/bridge/coop_bridge.h"
#include "task_order.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- who is stepping now (the frame contract's second run-time check) -----
 *
 * The background queue is given time by its own pump and by nothing else:
 * never from inside the script settle, the logic ticks (the packet pump
 * among them), the parallel queue's pump, or a task of another queue. Those
 * sites say so here while they run (App_QueueSiteEnter/Leave), and the
 * background pass checks on entry. The one owner exception is explicit: the
 * world job finishing its own job (App_WorldJobPoll), which the packet pump
 * asks for when a frame-locked job's window is full or the rig's framed
 * window wants it built at once.
 */
char const* g_app_queue_site;

char const*
App_QueueSiteEnter(char const* site)
{
    char const* previous = g_app_queue_site;

    assert(site);
    g_app_queue_site = site;
    return previous;
}

void
App_QueueSiteLeave(char const* previous)
{
    g_app_queue_site = previous;
}

char const*
App_QueueSiteNow(void)
{
    return g_app_queue_site;
}

void
app_background_entry_check(
    struct App* app,
    int owner)
{
    assert(app);
    TaskRunner_CheckBackgroundEntry(
        &app->packet_runner, &app->frame_runner, &app->background_runner, g_app_queue_site, owner);
}

/* App_RunOnce is on the stack (a counter, not a flag: the hover frames are
 * sequential App_RunOnce calls, never nested ones, but a count cannot be
 * left wrong by either). */
int g_app_run_once_depth;

/*
 * TORIRS_QUEUE_CONTRACT_TRACE: what one background job was given while it
 * was pending, reported when it commits -- the check that a rebuild in
 * progress still lets frames through (frames, committed), and
 * that the job is given time both before the picture and after it.
 * Process-wide like the trace; a client has one world job at a time.
 */
struct AppJobTally g_job_tally;

/*
 * TORIRS_QUEUE_CONTRACT_TRACE: what the frame side of the contract did since
 * the last report, for the loop's summary line (App_QueueContractTraceLine).
 * Process-wide like the trace itself; a client has one App.
 */
struct AppContractTally g_contract_tally;

void
app_contract_note_background_floor(void)
{
    g_contract_tally.floor_pumps++;
}

int
App_QueueParkedPrint(struct App const* app)
{
    int n = 0;

    assert(app);
    n += TaskRunner_PrintParked(&app->packet_runner, stderr);
    n += TaskRunner_PrintParked(&app->frame_runner, stderr);
    n += TaskRunner_PrintParked(&app->background_runner, stderr);
    /* And who awaits whom under the main queue's head (its inline child and
     * its spawned children, from the tasks' parent links). */
    {
        struct TaskRunner const* const others[2] = { &app->frame_runner, &app->background_runner };
        (void)TaskRunner_PrintTree(&app->packet_runner, others, 2, stderr);
    }
    return n;
}

int
App_QueueContractTraceLine(
    struct App const* app,
    char* out,
    int out_size)
{
    int len = 0;

    assert(app);
    assert(out);
    assert(out_size > 0);
    /* What is parked on what, every queue, each down to what it bottoms out
     * in (a read, a count, a cycle, a running owner). */
    (void)App_QueueParkedPrint(app);
    len += snprintf(out + len, (size_t)(out_size - len), "withheld");
    for( int i = 0; i < SETTLE_GATE_WITHHOLD_COUNT && len < out_size; i++ )
        if( g_contract_tally.withheld[i] )
            len += snprintf(
                out + len,
                (size_t)(out_size - len),
                " %s=%d",
                SettleGate_WithholdName((enum SettleGateWithhold)i),
                g_contract_tally.withheld[i]);
    if( len < out_size )
        len += snprintf(
            out + len,
            (size_t)(out_size - len),
            "; parallel pumps=%d (between frames %d: main passes %ld; background passes %ld) "
            "ended waiting=%d; background floor pumps=%d",
            g_contract_tally.pumps,
            g_contract_tally.pumps_between,
            g_contract_tally.between_main_passes,
            g_contract_tally.between_background_passes,
            g_contract_tally.pumps_waiting,
            g_contract_tally.floor_pumps);
    /* The longest step is a measurement (task_profiling.h). */
    if( len < out_size && !TASK_PROFILING )
        len += snprintf(out + len, (size_t)(out_size - len), " longest step " TASK_PROFILING_NOT_COMPILED_IN);
    else if( len < out_size )
        len += snprintf(
            out + len,
            (size_t)(out_size - len),
            " longest step %.2f ms (%s)",
            (double)TaskProf_LongestStepUs(&app->background_runner) / 1000.0,
            TaskProf_LongestStepName(&app->background_runner)[0] ? TaskProf_LongestStepName(&app->background_runner)
                                                                 : "-");
    memset(&g_contract_tally, 0, sizeof(g_contract_tally));
    return len;
}

/*
 * TORIRS_FRAME_LATCH=1 -- report the visual latch, one line per episode.
 *
 * App_RunOnce withholds a frame (returns 0) whenever a server-tick UI
 * transaction is mid-flight, and the shell then re-presents the last committed
 * frame. One or two frames of that is the mechanism working; a run of them is a
 * visible freeze, and the trace alone cannot say which of the three exits held
 * it. This counts the run and names the exits that made it up.
 */
/* TORIRS_FRAME_LATCH, read once: asked on every parallel pass under a parked
 * main-queue head (App_DrainMain), and getenv walks the environment. */
int
app_frame_latch_on(void)
{
    static int enabled = -1;

    if( enabled < 0 )
    {
        char const* v = getenv("TORIRS_FRAME_LATCH");
        enabled = (v && v[0] && v[0] != '0') ? 1 : 0;
    }
    return enabled;
}

void
app_frame_latch_note(
    struct App* app,
    char const* reason)
{
    static int frames;
    static int logic_at_open;
    static char const* reasons[8];
    static int counts[8];
    static int nreasons;

    if( !app_frame_latch_on() )
        return;

    if( reason )
    {
        int i;

        if( !frames )
        {
            nreasons = 0;
            logic_at_open = (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial);
        }
        frames++;
        for( i = 0; i < nreasons; i++ )
            if( reasons[i] == reason )
                break;
        if( i == nreasons && nreasons < (int)(sizeof reasons / sizeof reasons[0]) )
        {
            reasons[nreasons] = reason;
            counts[nreasons] = 0;
            nreasons++;
        }
        if( i < (int)(sizeof counts / sizeof counts[0]) )
            counts[i]++;
        return;
    }

    if( frames )
    {
        char line[256];
        int n = snprintf(
            line,
            sizeof line,
            "frame_latch: held %d frames, %d logic ticks:",
            frames,
            (int)FrameClockSerial_LogicCycle(&app->frame_clock.serial) - logic_at_open);
        for( int i = 0; i < nreasons && n < (int)sizeof line; i++ )
            n += snprintf(line + n, sizeof line - n, " %s=%d", reasons[i], counts[i]);
        TORIRS_LOG("%s\n", line);
        frames = 0;
    }
}

/*
 * TORIRS_TASKQ_STATS=<file>: the task-queue refactor's measurements, in a
 * TASK_PROFILING build only (nothing is opened or written without it). One
 * row per frame:
 *   F frame frame_us main_len parallel_len background_len parallel_passes
 *     background_passes parallel_reads background_reads parallel_reads_max
 *     background_reads_max background_steps floor_us floor_over_us cycle
 * (lengths after the frame's background floor; passes and reads since the
 * last row; *_reads_max the most one pass handed the platform; cycle the
 * client cycle the frame's logic reached), and one row
 * per continuation as it is released:
 *   C kind name detached_frame ended_frame cancelled cancel_cause applied
 *     detached_cycle ended_cycle applied_cycle waited
 * (cancel_cause RS_PENDING_PROF_CANCEL_*; the cycles are client cycles), and
 * one row per event a continuation's starter or body reports
 * (app_taskq_stats_event: a request and what came of it, a release):
 *   E what name frame cycle value
 */
static FILE*
app_taskq_stats_file(void)
{
    static int opened;
    static FILE* file;

    if( !TASK_PROFILING )
        return NULL;
    if( !opened )
    {
        /* Telemetry's task_profile source (alias TORIRS_TASKQ_STATS). */
        char const* path = ToriTelemetry_AliasValue("TORIRS_TASKQ_STATS");

        opened = 1;
        if( path && path[0] )
        {
            file = fopen(path, "w");
            assert(file);
        }
    }
    return file;
}

/*
 * TORIRS_TASK_ORDER=<file>: every step of every queue and of the want table, in
 * the order they ran (task_order.h), in a TASK_PROFILING build only. The
 * process's first App is the one written. Asked at every pump, answered once.
 */
void
app_task_order_begin(struct App* app)
{
    static struct TaskOrder order;
    static int asked;
    char const* path;

    if( !TASK_PROFILING || asked )
        return;
    asked = 1;
    /* Telemetry's task_profile source (alias TORIRS_TASK_ORDER). */
    path = ToriTelemetry_AliasValue("TORIRS_TASK_ORDER");
    if( !path || !path[0] )
        return;
    order.file = fopen(path, "w");
    assert(order.file);
    order.turn = &app->frame_clock.serial.logic_cycle;
    app->packet_runner.prof.order = &order;
    app->frame_runner.prof.order = &order;
    app->background_runner.prof.order = &order;
    RS_Pending_ProfSetOrder(app->pending, &order);
    CoopBridge_SetOrder(app->coop, &order);
}

static int
app_taskq_queue_len(struct TaskRunner const* runner)
{
    int n = 0;

    for( struct ToriRS_Task const* t = runner->queue ? runner->queue->head : NULL; t; t = t->next )
        n++;
    /* And the sealed ones that have their turns among them. */
    return n + (runner->queue && runner->queue->sealed ? runner->queue->sealed->count : 0);
}

/* The frame's deferred pass, as TORIRS_TASKQ_STATS reports it: how long it
 * ran and how far past its deadline it ended (0 with no deadline). Written
 * by app_deferred_floor_pass in a TASK_PROFILING build. */
uint64_t g_stats_floor_us;
uint64_t g_stats_floor_over_us;

void
app_taskq_stats_frame(
    struct App* app,
    uint64_t frame_us)
{
    static long passes_par;
    static long passes_bg;
    static long runs_bg;
    FILE* file = app_taskq_stats_file();

    if( !file )
        return;
    fprintf(
        file,
        "F %u %llu %d %d %d %ld %ld %llu %llu %u %u %ld %llu %llu %u\n",
        (unsigned)FrameClockSerial_RunOnce(&app->frame_clock.serial),
        (unsigned long long)frame_us,
        app_taskq_queue_len(&app->packet_runner),
        app_taskq_queue_len(&app->frame_runner),
        app_taskq_queue_len(&app->background_runner),
        app->frame_runner.passes - passes_par,
        app->background_runner.passes - passes_bg,
        (unsigned long long)app->frame_runner.prof.reads_sent,
        (unsigned long long)app->background_runner.prof.reads_sent,
        (unsigned)app->frame_runner.prof.reads_sent_pass_max,
        (unsigned)app->background_runner.prof.reads_sent_pass_max,
        app->background_runner.tasks_run - runs_bg,
        (unsigned long long)g_stats_floor_us,
        (unsigned long long)g_stats_floor_over_us,
        (unsigned)FrameClockSerial_LogicCycle(&app->frame_clock.serial));
    passes_par = app->frame_runner.passes;
    passes_bg = app->background_runner.passes;
    runs_bg = app->background_runner.tasks_run;
    g_stats_floor_us = 0;
    g_stats_floor_over_us = 0;
    app->frame_runner.prof.reads_sent = 0;
    app->frame_runner.prof.reads_sent_pass_max = 0;
    app->background_runner.prof.reads_sent = 0;
    app->background_runner.prof.reads_sent_pass_max = 0;
}

void
app_taskq_stats_continuation(
    struct App const* app,
    struct RS_Continuation const* cont)
{
    FILE* file = app_taskq_stats_file();

    assert(app);
    assert(cont);
    if( !file )
        return;
    fprintf(
        file,
        "C %u %s %u %u %u %u %u %u %u %u %u\n",
        (unsigned)cont->kind,
        cont->def ? cont->def->name : "-",
        (unsigned)cont->prof_listed_frame,
        (unsigned)FrameClockSerial_RunOnce(&app->frame_clock.serial),
        (unsigned)cont->cancelled,
        (unsigned)cont->prof_cancel_cause,
        (unsigned)cont->prof_applied,
        (unsigned)cont->arrived_cycle,
        (unsigned)FrameClockSerial_LogicCycle(&app->frame_clock.serial),
        (unsigned)cont->prof_applied_cycle,
        (unsigned)cont->prof_waited);
}

void
app_taskq_stats_event(
    struct App const* app,
    char const* what,
    char const* name,
    int value)
{
    FILE* file = app_taskq_stats_file();

    assert(app);
    assert(what);
    assert(name);
    if( !file )
        return;
    fprintf(
        file,
        "E %s %s %u %u %d\n",
        what,
        name,
        (unsigned)FrameClockSerial_RunOnce(&app->frame_clock.serial),
        (unsigned)FrameClockSerial_LogicCycle(&app->frame_clock.serial),
        value);
}
