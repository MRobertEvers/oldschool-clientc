#ifndef PLATFORM_WORKER_THREAD_H
#define PLATFORM_WORKER_THREAD_H

/*
 * THE PLATFORM'S WORKER THREAD, THE GAME THREAD'S END.
 *
 * The platform gives the client (at most) one worker thread: a native thread
 * (platform_worker_pthread.c, platform_worker_win32.c) or a Web Worker
 * (platform_worker_web.js). This object is the platform's hold on it, one per
 * App: it creates the thread when a subsystem's sender first needs it, keeps
 * it for the session -- an idle subsystem does not take it down -- and stops
 * it only when the App ends (ToriPlatform_WorkerThread_Free); a thread that
 * dies is lost for the session, for every subsystem at once. Nothing else
 * starts, stops or owns it.
 *
 * On the thread run the SUBSYSTEMS registered with the platform
 * (platform_worker.h, platform_worker_host.c). Each has a channel number on
 * the wire and one sender on the game thread:
 *
 *   TORIPLATFORM_WORKER_CHANNEL_TASKS   the task subsystem (Task / TaskWorker
 *        conversations, taskworker/taskworker.h). Sent ONLY by the TaskWorker
 *        service (taskworker_threaded.c), for its clients' awaited
 *        TaskWorker_X_Client* messages.
 *   TORIPLATFORM_WORKER_CHANNEL_IO      the IO subsystem: the platform IO
 *        harness's own commands -- decompress a stored archive -- with no
 *        task, pair or client in it (platform/platform_worker_decode.h). Sent
 *        ONLY by the game thread's IO executor (platform_x_io.c,
 *        platform_web_io.js).
 *   TORIPLATFORM_WORKER_CHANNEL_COOP    the coop subsystem: sealed tasks. Sent
 *        ONLY by the coop runtime's carrier (coop/coop_carrier_platform.h).
 *
 * What a sender posts is a wire block (struct TaskWorker_Wire; the header's
 * `channel` names the subsystem), MOVED into the platform's mailbox; nothing
 * is shared and nothing waits. What comes back is sorted by channel. The
 * worker's memory cap (PLATFORM_WORKER_HEAP_MAX, 128 MB) covers the whole
 * thread, every subsystem together. A TaskWorker service made without the
 * App's (a test) makes one of its own. Game thread only.
 */

#include "platform/platform_worker.h"

#include <stdint.h>

struct TaskWorker_Wire;

enum ToriPlatform_WorkerChannel
{
    TORIPLATFORM_WORKER_CHANNEL_TASKS = 0,
    TORIPLATFORM_WORKER_CHANNEL_IO = 1,
    /* The client monitor's: the worker LOOP's own commands (MONITOR_ON,
     * MONITOR_OFF, STATS; platform_worker_host.h), no subsystem's. Sent only
     * while the Client Settings Status page is open (perf/client_monitor.c). */
    TORIPLATFORM_WORKER_CHANNEL_MONITOR = 2,
    /* The coop runtime's: sealed tasks (coop/coop_carrier_platform.h). */
    TORIPLATFORM_WORKER_CHANNEL_COOP = 3,
    TORIPLATFORM_WORKER_CHANNEL_COUNT
};

/* The thread has not been started. */
#define TORIPLATFORM_WORKER_THREAD_NONE (-1)

struct ToriPlatform_WorkerThread;

struct ToriPlatform_WorkerThread*
ToriPlatform_WorkerThread_New(void);

/* Stop it (if running) and free it. Accepts NULL. */
void
ToriPlatform_WorkerThread_Free(struct ToriPlatform_WorkerThread* thread);

/* What this device can spare (Platform_Worker_Budget, asked once), its heap
 * held to the limit below. */
struct Platform_WorkerBudget const*
ToriPlatform_WorkerThread_Budget(struct ToriPlatform_WorkerThread* thread);

/*
 * The most the worker may hold, from the revision's RevConfig `[memory]
 * worker_heap_mb=` (App_Init): the budget's heap is the smaller of this and
 * what the platform says the device can spare. Before the thread starts --
 * the heap is the started worker's for the session -- and at most
 * PLATFORM_WORKER_HEAP_MAX.
 */
void
ToriPlatform_WorkerThread_SetHeapLimit(
    struct ToriPlatform_WorkerThread* thread,
    size_t heap_bytes);

/*
 * The running thread, started now if it is not (the budget's heap): NULL when
 * the device has none to give, the platform could not start one, or it died
 * earlier this session (it is never started again then). `*generation` (may
 * be NULL) is the thread's start count: a subsystem's sender whose
 * subsystem keeps a setup sends it when the generation it set up is not
 * this one.
 */
struct Platform_Worker*
ToriPlatform_WorkerThread_Worker(
    struct ToriPlatform_WorkerThread* thread,
    uint32_t* generation);

/* Post one wire block to the subsystem on `channel` (the thread is running:
 * ToriPlatform_WorkerThread_Worker). MOVES it. */
void
ToriPlatform_WorkerThread_Post(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    struct TaskWorker_Wire* wire);

/* One block the subsystem on `channel` sent back, or NULL. The caller owns it. */
struct TaskWorker_Wire*
ToriPlatform_WorkerThread_Take(
    struct ToriPlatform_WorkerThread* thread,
    int channel);

/* PLATFORM_WORKER_STARTING / READY / DEAD, or TORIPLATFORM_WORKER_THREAD_NONE
 * (not started). A thread seen DEAD is lost for the session. */
int
ToriPlatform_WorkerThread_State(struct ToriPlatform_WorkerThread* thread);

/* It died this session (no channel will get it again). */
int
ToriPlatform_WorkerThread_Lost(struct ToriPlatform_WorkerThread const* thread);

/*
 * What the subsystem on `channel` may hold in the worker's heap from now on,
 * as its sender declares it; and the bytes of the budget the other channels
 * have not declared. The senders admit by this, so that together they fit.
 */
void
ToriPlatform_WorkerThread_SetHeld(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    size_t bytes);

size_t
ToriPlatform_WorkerThread_Room(
    struct ToriPlatform_WorkerThread* thread,
    int channel);

/* Test hook: the thread dies as a crash would (Platform_Worker_Kill). */
void
ToriPlatform_WorkerThread_Kill(struct ToriPlatform_WorkerThread* thread);

/* The run may use the thread this frame (not frame-locked): set by the App
 * once a frame (where it pumps the TaskWorker service), read by every
 * subsystem's sender. 1 until set. */
void
ToriPlatform_WorkerThread_SetAllowed(
    struct ToriPlatform_WorkerThread* thread,
    int allowed);

int
ToriPlatform_WorkerThread_Allowed(struct ToriPlatform_WorkerThread const* thread);

#endif
