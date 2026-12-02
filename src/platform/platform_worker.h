#ifndef PLATFORM_WORKER_H
#define PLATFORM_WORKER_H

/*
 * The platform's worker seam: a MAILBOX to a thread that runs worker halves
 * (taskworker/taskworker.h), asked for the way a read is asked for. A
 * platform with none to give says so, and every conversation runs inline.
 *
 * Nothing here waits and nothing is shared. The game thread posts a block
 * and, later, takes one; a block changes owner when it is posted and is
 * never readable from two threads at once. The thread on the other side
 * hosts a worker program (TaskWorker_Program*) of its own: on a native
 * thread the same process's code with its own state, in the browser a Web
 * Worker with its own WebAssembly instance and memory.
 *
 *   native (macOS, Linux, Android)   platform_worker_pthread.c: one pthread,
 *                                    a mutex and a condition variable.
 *   Windows (XP and 10/11)           platform_worker_win32.c: one
 *                                    _beginthreadex thread, a critical
 *                                    section and an auto-reset event (what
 *                                    XP has).
 *   browser                          platform_worker_web.js: a Web Worker
 *                                    running the worker module
 *                                    (torirs_worker.js / .wasm); blocks are
 *                                    copied out of the C heap, transferred
 *                                    as ArrayBuffers, copied into the other
 *                                    side's heap on receipt.
 *   any build without a thread       platform_worker_none.c: the budget is 0.
 *
 * The service (taskworker.c) is the only caller.
 */

#include <stddef.h>

struct TaskWorker_Wire;

/* The most a worker may hold, on every platform (the owner's limit): the
 * browser's worker module is linked with this as its maximum memory, a native
 * worker thread's allocations are capped at it (ToriMem_WorkerCap), and every
 * budget's heap_bytes is clamped to it. */
#define PLATFORM_WORKER_HEAP_MAX ((size_t)128u * 1024u * 1024u)

struct Platform_WorkerBudget
{
    /* Worker threads this device can spare: 0 means none, run inline. */
    int workers;
    /* What one worker's heap can hold, at most PLATFORM_WORKER_HEAP_MAX (the
     * browser: its module's memory; native: the cap its thread is held to).
     * Admission keeps the open conversations' peaks within it. */
    size_t heap_bytes;
};

/* What this device can spare (TORIRS_WORKERS=0 forces none). */
void
Platform_Worker_Budget(struct Platform_WorkerBudget* out);

struct Platform_Worker;

/* Start one. Asynchronous where the platform is (the browser loads a
 * module): blocks posted while it STARTS wait and are delivered in order.
 * NULL when it could not be started at all. */
struct Platform_Worker*
Platform_Worker_Start(size_t heap_bytes);

/* Post one wire block (`size` bytes in all, header included). MOVES it.
 * Never waits. */
void
Platform_Worker_Post(
    struct Platform_Worker* worker,
    struct TaskWorker_Wire* wire,
    int size);

/* One wire block that has arrived, or NULL. The caller owns it (a
 * TaskWorker_Threaded_WireNew block in this side's heap). Never waits. */
struct TaskWorker_Wire*
Platform_Worker_Take(struct Platform_Worker* worker);

#define PLATFORM_WORKER_STARTING 0
#define PLATFORM_WORKER_READY 1
#define PLATFORM_WORKER_DEAD 2

int
Platform_Worker_State(struct Platform_Worker const* worker);

/* End it and give its memory back. Blocks it still held are freed. Accepts
 * NULL. */
void
Platform_Worker_Stop(struct Platform_Worker* worker);

/* Test hook: the worker dies as a crash would -- it answers nothing more and
 * its state becomes DEAD. */
void
Platform_Worker_Kill(struct Platform_Worker* worker);

#endif
