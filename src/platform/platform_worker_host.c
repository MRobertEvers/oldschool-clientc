/*
 * THE PLATFORM'S WORKER LOOP: what the platform runs on its worker thread
 * (see platform_worker_host.h). It starts every registered subsystem when the
 * thread starts, routes each block to the subsystem its `channel` names,
 * gives each a turn, and collects their replies.
 *
 * The turn and the replies go through the host's TURN TABLE: the registered
 * subsystems, or -- while the client monitor has said MONITOR_ON -- measuring
 * twins of them (below). A loop the monitor has not spoken to runs the plain
 * table and nothing else: no test, no clock read, no counter.
 */
#include "platform/platform_worker_host.h"

#include "mem/torirs_mem.h"
#include "perf/client_monitor.h"
#include "platform/platform_worker.h"
#include "platform/platform_worker_thread.h"
#include "taskworker/taskworker.h"

#include <assert.h>
#include <string.h>

#if TORIRS_CLIENT_MONITOR
#include "platform/platform_thread_stats.h"
#if defined(__EMSCRIPTEN__)
#include <emscripten/heap.h>
#endif
#endif

/* THE REGISTERED SUBSYSTEMS, in turn order: the IO subsystem first (its
 * commands are small and bounded, and what the game thread's next frames
 * may need), then the coop runtime's sealed tasks, then the task subsystem (a
 * slice per hosted worker half). */
extern struct ToriPlatform_WorkerSubsystem const ToriPlatform_WorkerDecode_Subsystem;
extern struct ToriPlatform_WorkerSubsystem const CoopWorker_Subsystem;
extern struct ToriPlatform_WorkerSubsystem const TaskWorker_Subsystem;

static struct ToriPlatform_WorkerSubsystem const* const k_subsystems[] = {
    &ToriPlatform_WorkerDecode_Subsystem,
    &CoopWorker_Subsystem,
    &TaskWorker_Subsystem,
};
#define SUBSYSTEM_COUNT ((int)(sizeof(k_subsystems) / sizeof(k_subsystems[0])))

/* The slice a subsystem's turn is given. */
#define HOST_TURN_SLICE_US TASKWORKER_TURN_SLICE_US

#if TORIRS_CLIENT_MONITOR
/* The monitor's state: what it has measured, and the twins' own states (each
 * twin is handed this, and reaches the subsystem it wraps through it). */
struct HostMonitor
{
    struct ToriPlatform_WorkerHost* host;
    uint64_t turn_t0_us;
    uint64_t busy_us;
    bool thread_ok;
    struct ToriPlatform_Thread thread;
    /* A STATS answer waiting for the last twin's reply turn. */
    struct TaskWorker_Wire* answer;
};
#endif

/* What a block's channel is routed to: the subsystems, and -- built with the
 * monitor -- the loop's own commands after them, so a subsystem's block finds
 * its row exactly as it did without one. */
#if TORIRS_CLIENT_MONITOR
#define ROUTE_COUNT (SUBSYSTEM_COUNT + 1)
static struct ToriPlatform_WorkerSubsystem const k_monitor_route;
#else
#define ROUTE_COUNT SUBSYSTEM_COUNT
#endif

struct ToriPlatform_WorkerHost
{
    /* By route: the subsystems' states, then (the monitor's route) the host. */
    void* state[ROUTE_COUNT];
    /* What the turn and the replies run: k_subsystems with `state`, or the
     * monitor's twins with `monitored_state`. */
    struct ToriPlatform_WorkerSubsystem const* const* turns;
    void* const* turn_state;
#if TORIRS_CLIENT_MONITOR
    struct HostMonitor monitor;
    void* monitored_state[SUBSYSTEM_COUNT];
#endif
};

static struct ToriPlatform_WorkerSubsystem const* const k_routes[ROUTE_COUNT] = {
    &ToriPlatform_WorkerDecode_Subsystem,
    &CoopWorker_Subsystem,
    &TaskWorker_Subsystem,
#if TORIRS_CLIENT_MONITOR
    &k_monitor_route,
#endif
};

static int
host_subsystem_for(int channel)
{
    for( int i = 0; i < ROUTE_COUNT; i++ )
        if( k_routes[i]->channel == channel )
            return i;
    return -1;
}

/* ---- the client monitor's twins ------------------------------------------ */

#if TORIRS_CLIENT_MONITOR
/* The first subsystem's turn, the clock read as the loop's turn starts. */
static int
twin_first_turn(
    void* state,
    uint64_t slice_us)
{
    struct HostMonitor* monitor = state;

    monitor->turn_t0_us = TaskWorker_NowUs();
    return k_subsystems[0]->turn(monitor->host->state[0], slice_us);
}

static struct TaskWorker_Wire*
twin_first_take_reply(void* state)
{
    struct HostMonitor* monitor = state;

    return k_subsystems[0]->take_reply(monitor->host->state[0]);
}

/* The last subsystem's turn, and the clock read as the loop's turn ends. */
static int
twin_last_turn(
    void* state,
    uint64_t slice_us)
{
    struct HostMonitor* monitor = state;
    int const busy = k_subsystems[SUBSYSTEM_COUNT - 1]->turn(monitor->host->state[SUBSYSTEM_COUNT - 1], slice_us);

    monitor->busy_us += TaskWorker_NowUs() - monitor->turn_t0_us;
    return busy;
}

/* The last subsystem's replies, after a STATS answer when one is waiting. */
static struct TaskWorker_Wire*
twin_last_take_reply(void* state)
{
    struct HostMonitor* monitor = state;
    struct TaskWorker_Wire* const answer = monitor->answer;

    if( answer )
    {
        monitor->answer = NULL;
        return answer;
    }
    return k_subsystems[SUBSYSTEM_COUNT - 1]->take_reply(monitor->host->state[SUBSYSTEM_COUNT - 1]);
}

_Static_assert(SUBSYSTEM_COUNT == 3, "a twin for the first and the last subsystem; the middle one as it is");

static struct ToriPlatform_WorkerSubsystem const k_twin_first = {
    .name = "monitor:first",
    .channel = TORIPLATFORM_WORKER_CHANNEL_IO,
    .turn = twin_first_turn,
    .take_reply = twin_first_take_reply,
};
static struct ToriPlatform_WorkerSubsystem const k_twin_last = {
    .name = "monitor:last",
    .channel = TORIPLATFORM_WORKER_CHANNEL_TASKS,
    .turn = twin_last_turn,
    .take_reply = twin_last_take_reply,
};
static struct ToriPlatform_WorkerSubsystem const* const k_monitored[SUBSYSTEM_COUNT] = {
    &k_twin_first,
    &CoopWorker_Subsystem,
    &k_twin_last,
};

/* What the loop and its subsystems keep, read now: a STATS answer. */
static struct TaskWorker_Wire*
host_monitor_answer(struct ToriPlatform_WorkerHost* host)
{
    struct ToriPlatform_WorkerMonitorStats* stats =
        TaskWorker_Threaded_BlockNew((int)sizeof(struct ToriPlatform_WorkerMonitorStats));
    struct TaskWorker_Wire* wire;
    void* const program = ToriPlatform_WorkerHost_State(host, TORIPLATFORM_WORKER_CHANNEL_TASKS);
    int reads = 0;
    int misses = 0;

    stats->now_us = TaskWorker_NowUs();
    stats->busy_us = host->monitor.busy_us;
    if( host->monitor.thread_ok && ToriPlatform_ThreadCpuUs(&host->monitor.thread, &stats->cpu_us) )
        stats->cpu_known = 1;
    stats->heap_in_use = (uint64_t)ToriMem_CapLive(ToriMem_WorkerCap());
#if defined(__EMSCRIPTEN__)
    /* The worker module's own heap: what its in-use figure is a share of. */
    stats->heap_size = (uint64_t)emscripten_get_heap_size();
    stats->heap_size_known = 1;
#endif
    stats->hosted = TaskWorker_ProgramHosted(program);
    TaskWorker_ProgramStoreCounts(program, &reads, &misses);
    stats->store_reads = reads;
    stats->store_misses = misses;
    wire = TaskWorker_Threaded_BlockWire(stats);
    wire->what = TORIPLATFORM_WORKER_MONITOR_ANSWER;
    wire->channel = TORIPLATFORM_WORKER_CHANNEL_MONITOR;
    return wire;
}

/* The loop's own commands (platform_worker_host.h); `state` is the host. */
static void
host_monitor_message(
    void* state,
    struct TaskWorker_Wire* wire)
{
    struct ToriPlatform_WorkerHost* const host = state;
    int const what = wire->what;

    assert(wire->channel == TORIPLATFORM_WORKER_CHANNEL_MONITOR);
    TaskWorker_Threaded_WireFree(wire);
    if( what == TORIPLATFORM_WORKER_MONITOR_ON )
    {
        /* The game thread says ON once per open and OFF once per close. */
        assert(host->turns == k_subsystems);
        host->monitor.busy_us = 0;
        if( !host->monitor.thread_ok )
            host->monitor.thread_ok = ToriPlatform_ThreadSelf(&host->monitor.thread);
        host->turns = k_monitored;
        host->turn_state = host->monitored_state;
    }
    else if( what == TORIPLATFORM_WORKER_MONITOR_OFF )
    {
        assert(host->turns == k_monitored);
        if( host->monitor.answer )
            TaskWorker_Threaded_WireFree(host->monitor.answer);
        host->monitor.answer = NULL;
        host->turns = k_subsystems;
        host->turn_state = host->state;
    }
    else
    {
        assert(what == TORIPLATFORM_WORKER_MONITOR_STATS);
        /* Only an armed loop is asked; a second ask before the first answer
         * went replaces it. */
        assert(host->turns == k_monitored);
        if( host->monitor.answer )
            TaskWorker_Threaded_WireFree(host->monitor.answer);
        host->monitor.answer = host_monitor_answer(host);
    }
}

/* A route, not a subsystem: no start, stop, turn or reply of its own. */
static struct ToriPlatform_WorkerSubsystem const k_monitor_route = {
    .name = "monitor",
    .channel = TORIPLATFORM_WORKER_CHANNEL_MONITOR,
    .message = host_monitor_message,
};
#endif /* TORIRS_CLIENT_MONITOR */

/* ---- the loop ------------------------------------------------------------- */

struct ToriPlatform_WorkerHost*
ToriPlatform_WorkerHost_New(void)
{
    struct ToriPlatform_WorkerHost* host = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*host));

    assert(host);
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
    {
        assert(k_subsystems[i]->channel >= 0);
        assert(k_subsystems[i]->channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
        host->state[i] = k_subsystems[i]->start();
    }
    host->turns = k_subsystems;
    host->turn_state = host->state;
#if TORIRS_CLIENT_MONITOR
    host->state[SUBSYSTEM_COUNT] = host;
    host->monitor.host = host;
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
        host->monitored_state[i] = &host->monitor;
    host->monitored_state[1] = host->state[1];
#endif
    return host;
}

void
ToriPlatform_WorkerHost_Free(struct ToriPlatform_WorkerHost* host)
{
    if( !host )
        return;
#if TORIRS_CLIENT_MONITOR
    if( host->monitor.answer )
        TaskWorker_Threaded_WireFree(host->monitor.answer);
#endif
    for( int i = SUBSYSTEM_COUNT - 1; i >= 0; i-- )
        k_subsystems[i]->stop(host->state[i]);
    ToriMem_Free(ToriMem_Assets(), host);
}

void
ToriPlatform_WorkerHost_Message(
    struct ToriPlatform_WorkerHost* host,
    struct TaskWorker_Wire* wire)
{
    int at;

    assert(host);
    assert(wire);
    at = host_subsystem_for(wire->channel);
    /* The game thread sends only on a routed channel. */
    assert(at >= 0);
    k_routes[at]->message(host->state[at], wire);
}

int
ToriPlatform_WorkerHost_Turn(struct ToriPlatform_WorkerHost* host)
{
    int busy = 0;

    assert(host);
    /* Every subsystem a turn of one slice each, in order. A command of the
     * IO subsystem that arrives during the task subsystem's turn waits for
     * the end of that turn: at most a slice per hosted half plus the one
     * step that crosses its slice. */
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
        busy |= host->turns[i]->turn(host->turn_state[i], HOST_TURN_SLICE_US);
    return busy;
}

struct TaskWorker_Wire*
ToriPlatform_WorkerHost_TakeReply(struct ToriPlatform_WorkerHost* host)
{
    assert(host);
    /* Each subsystem stamps its blocks with its channel (a STATS answer with
     * the monitor's). */
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
    {
        struct TaskWorker_Wire* wire = host->turns[i]->take_reply(host->turn_state[i]);

        if( wire )
        {
            assert(wire->channel >= 0);
            assert(wire->channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
            return wire;
        }
    }
    return NULL;
}

void*
ToriPlatform_WorkerHost_State(
    struct ToriPlatform_WorkerHost* host,
    int channel)
{
    int at;

    assert(host);
    at = host_subsystem_for(channel);
    /* A subsystem's: the monitor's route holds the host, not a state. */
    assert(at >= 0);
    assert(at < SUBSYSTEM_COUNT);
    return host->state[at];
}

int
ToriPlatform_WorkerHost_Plain(struct ToriPlatform_WorkerHost const* host)
{
    assert(host);
    return host->turns == k_subsystems && host->turn_state == host->state;
}
