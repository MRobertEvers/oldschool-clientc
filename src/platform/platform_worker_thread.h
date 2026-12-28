#ifndef PLATFORM_WORKER_THREAD_H
#define PLATFORM_WORKER_THREAD_H

/*
 * THE PLATFORM'S WORKER THREAD, THE GAME THREAD'S END.
 *
 * The platform gives the client (at most) one worker thread: a native thread
 * (platform_worker_pthread.c, platform_worker_win32.c) or a Web Worker
 * (platform_worker_web.js). This object is the platform's hold on it, one per
 * App. STARTUP decides whether the run should have the thread and starts it
 * (ToriPlatform_WorkerThread_Start, once; main/main_boot_worker.c); a
 * subsystem is given the running thread or none, and shares it. None may
 * start one, here or of its own: how many threads the client runs is one
 * number, decided in one place. The thread is kept for the session -- an idle
 * subsystem does not take it down -- and stops only when the App ends
 * (ToriPlatform_WorkerThread_Free); one that dies is lost for the session,
 * for every subsystem at once.
 *
 * On the thread run the SUBSYSTEMS registered with the platform
 * (platform_worker.h, platform_worker_host.c). Each has a channel number on
 * the wire and one sender on the game thread:
 *
 *   TORIPLATFORM_WORKER_CHANNEL_COOP    the coop subsystem: sealed tasks. Sent
 *        ONLY by the coop runtime's carrier (task/workers/task_carrier_platform.h).
 *
 * What a sender posts is a wire block (task/task_wire.h; the header's
 * `channel` names the subsystem), MOVED into the platform's mailbox; nothing
 * is shared and nothing waits. What comes back is sorted by channel. The
 * worker's memory cap (PLATFORM_WORKER_HEAP_MAX, 128 MB) covers the whole
 * thread, every subsystem together. Game thread only.
 */

#include "platform/platform_worker.h"

#include <stdint.h>

struct CoopWire;

enum ToriPlatform_WorkerChannel
{
    /* The client monitor's: the worker LOOP's own commands (MONITOR_ON,
     * MONITOR_OFF, STATS; platform_worker_host.h), no subsystem's. Sent only
     * while the Client Settings Status page is open (perf/client_monitor.c). */
    TORIPLATFORM_WORKER_CHANNEL_MONITOR = 0,
    /* The coop runtime's: sealed tasks (task/workers/task_carrier_platform.h). */
    TORIPLATFORM_WORKER_CHANNEL_COOP = 1,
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
 * Start the thread, with the budget's heap. Startup's to call, once, with
 * everything that could forbid it known; 0 when the device has none to give or
 * the platform could not start one.
 */
int
ToriPlatform_WorkerThread_Start(struct ToriPlatform_WorkerThread* thread);

/* It was started and has not been seen to die. */
int
ToriPlatform_WorkerThread_Running(struct ToriPlatform_WorkerThread const* thread);

/*
 * The running thread: NULL when startup started none, or it died earlier this
 * session (it is never started again then). `*generation` (may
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
    struct CoopWire* wire);

/* One block the subsystem on `channel` sent back, or NULL. The caller owns it. */
struct CoopWire*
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
 * once a frame (where it takes what the thread sent), read by every
 * subsystem's sender. 1 until set. */
void
ToriPlatform_WorkerThread_SetAllowed(
    struct ToriPlatform_WorkerThread* thread,
    int allowed);

int
ToriPlatform_WorkerThread_Allowed(struct ToriPlatform_WorkerThread const* thread);

/*
 * A renderer's work, on a platform whose thread takes it
 * (TORIPLATFORM_WORKER_USE_RENDERER, platform_features.h): work(argument, 0) here
 * and, if the worker is free to come, work(argument, 1) there at the same time;
 * back when both are. Here alone when the run may not use the worker this frame
 * (ToriPlatform_WorkerThread_SetAllowed) or it has died.
 */
void
ToriPlatform_WorkerThread_DrawTogether(
    struct ToriPlatform_WorkerThread* thread,
    void (*work)(void* argument, int worker),
    void* argument);

#endif
