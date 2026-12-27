#ifndef PLATFORM_WORKER_HOST_H
#define PLATFORM_WORKER_HOST_H

/*
 * THE PLATFORM'S WORKER LOOP, the worker thread's end. The platform runs it
 * on the thread it owns: platform_worker_pthread.c / platform_worker_win32.c
 * from their thread, the browser's worker module (taskworker_worker_main.c,
 * its entry points) from the platform's Web Worker. One host per thread.
 *
 * It starts every registered subsystem (platform_worker.h, struct
 * ToriPlatform_WorkerSubsystem; the rows are listed in
 * platform_worker_host.c) when the thread starts and stops them when it
 * ends; routes each block by its wire header's `channel` to its subsystem;
 * gives every subsystem a turn of one slice, in turn; and sends back their
 * replies with their channel. Registered now: the IO subsystem
 * (platform_worker_decode.c), the coop runtime's sealed tasks
 * (coop/coop_carrier_platform.c), then the task subsystem
 * (taskworker_threaded_program.c). Everything they hold is counted against
 * the thread's cap (ToriMem_WorkerCap, 128 MB), all subsystems together.
 */

#include <stdint.h>

struct TaskWorker_Wire;
struct ToriPlatform_WorkerHost;

struct ToriPlatform_WorkerHost*
ToriPlatform_WorkerHost_New(void);

void
ToriPlatform_WorkerHost_Free(struct ToriPlatform_WorkerHost* host);

/* A block from the game thread, for its channel. MOVES it. */
void
ToriPlatform_WorkerHost_Message(
    struct ToriPlatform_WorkerHost* host,
    struct TaskWorker_Wire* wire);

/* One turn of every channel. 1 when something can still run. */
int
ToriPlatform_WorkerHost_Turn(struct ToriPlatform_WorkerHost* host);

/* A block to send back (its `channel` set), the caller's, or NULL. */
struct TaskWorker_Wire*
ToriPlatform_WorkerHost_TakeReply(struct ToriPlatform_WorkerHost* host);

/* The state of the subsystem on `channel` (what its start returned): the
 * browser module's stats and store replacement reach the task subsystem's
 * program here. */
void*
ToriPlatform_WorkerHost_State(
    struct ToriPlatform_WorkerHost* host,
    int channel);

/*
 * THE LOOP'S OWN COMMANDS: the client monitor's, on
 * TORIPLATFORM_WORKER_CHANNEL_MONITOR (wire `what` below), answered by the
 * loop itself and not by any subsystem. MONITOR_ON swaps the loop's turn
 * table for measuring twins of its entries -- the first reads the clock as
 * the turn starts, the last as it ends, and the last's reply hands back a
 * STATS answer when one is asked -- and MONITOR_OFF swaps the plain table
 * back. With none sent, the loop runs its plain table: no test, no clock, no
 * counter. Built only with TORIRS_CLIENT_MONITOR.
 */
enum
{
    TORIPLATFORM_WORKER_MONITOR_ON = 1,
    TORIPLATFORM_WORKER_MONITOR_OFF = 2,
    TORIPLATFORM_WORKER_MONITOR_STATS = 3,
    /* worker -> game: struct ToriPlatform_WorkerMonitorStats */
    TORIPLATFORM_WORKER_MONITOR_ANSWER = 4,
};

/* A STATS answer: what the loop and its subsystems keep, read when asked.
 * Clocks are the worker's own (TaskWorker_NowUs), in microseconds. */
struct ToriPlatform_WorkerMonitorStats
{
    /* The worker's clock now, and the time its turns took since MONITOR_ON. */
    uint64_t now_us;
    uint64_t busy_us;
    /* The thread's own CPU time; cpu_known 0 where there is no thread clock
     * (the browser). */
    uint64_t cpu_us;
    /* ToriMem's count of what this thread holds (ToriMem_WorkerCap), and its
     * heap's size where it has one of its own (the browser's worker module:
     * heap_size_known 1). */
    uint64_t heap_in_use;
    uint64_t heap_size;
    int32_t cpu_known;
    int32_t heap_size_known;
    /* The task subsystem: worker halves hosted now, store reads asked and
     * found missing since it started. */
    int32_t hosted;
    int32_t store_reads;
    int32_t store_misses;
    int32_t pad;
};

/* The loop runs its plain turn table (no twin swapped in): for the test
 * that proves a MONITOR_OFF restores it. */
int
ToriPlatform_WorkerHost_Plain(struct ToriPlatform_WorkerHost const* host);

#endif
