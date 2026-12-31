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
 *   TORIPLATFORM_WORKER_CHANNEL_TASKS    the tasks subsystem: sealed tasks. Sent
 *        ONLY by the sealed tasks' carrier (task/workers/task_carrier_platform.h).
 *
 * What a sender posts is a wire block (task/task_wire.h; the header's
 * `channel` names the subsystem), MOVED into the platform's mailbox; nothing
 * is shared and nothing waits. What comes back is sorted by channel. The
 * worker's memory cap (PLATFORM_WORKER_HEAP_MAX, 128 MB) covers the whole
 * thread, every subsystem together. Game thread only.
 *
 * TWO WAYS TO USE IT, and the thread waits for both in one place:
 *
 *   mailbox    _Post, _Take      the block changes owner, nothing is shared, nobody
 *                                waits. Every platform that has a thread.
 *   signal     _Signal, _Join    shared memory, now. The thread looks at this first.
 *                                Where the chart has TORIPLATFORM_WORKER_SIGNAL
 *                                (platform_features.h).
 */

#include "platform/platform_worker.h"

#include <stdint.h>

struct TaskWire;

enum ToriPlatform_WorkerChannel
{
    /* The client monitor's: the worker LOOP's own commands (MONITOR_ON,
     * MONITOR_OFF, STATS; platform_worker_host.h), no subsystem's. Sent only
     * while the Client Settings Status page is open (perf/client_monitor.c). */
    TORIPLATFORM_WORKER_CHANNEL_MONITOR = 0,
    /* Sealed tasks' (task/workers/task_carrier_platform.h). */
    TORIPLATFORM_WORKER_CHANNEL_TASKS = 1,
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
    struct TaskWire* wire);

/* One block the subsystem on `channel` sent back, or NULL. The caller owns it. */
struct TaskWire*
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
 * Ask the thread to call work(argument) now, in this thread's memory
 * (TORIPLATFORM_WORKER_SIGNAL). Returns at once. The thread comes if it is
 * free before the Join, and does not otherwise, so the caller goes on with the
 * same work itself and is held up by nothing the thread is busy with. It does
 * not come at all when the run may not use it this frame
 * (ToriPlatform_WorkerThread_SetAllowed), it was not started, or it has died.
 *
 * Until the Join, `argument` stays where it is, and the two write no place in
 * common (platform_worker_share.h). One signal at a time, each with its Join.
 */
void
ToriPlatform_WorkerThread_Signal(
    struct ToriPlatform_WorkerThread* thread,
    void (*work)(void* argument),
    void* argument);

/* 1: it came, and is done. 0: it did not, and comes no more. Waits only for a
 * thread that has come. */
int
ToriPlatform_WorkerThread_Join(struct ToriPlatform_WorkerThread* thread);

#endif
