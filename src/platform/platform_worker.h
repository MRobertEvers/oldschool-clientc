#ifndef PLATFORM_WORKER_H
#define PLATFORM_WORKER_H

/*
 * THE PLATFORM'S WORKER THREAD. The platform creates it, owns it, schedules
 * it and stops it; nothing else does. What runs on it are SUBSYSTEMS, each
 * registered with the platform (struct ToriPlatform_WorkerSubsystem below:
 * its entry points for a block arriving and for a turn), and the platform's
 * worker loop (platform_worker_host.c) is what dispatches to them:
 *
 *   the tasks subsystem  the sealed tasks: one TaskLoop over
 *                        the client's kinds (task/workers/task_carrier_platform.c,
 *                        TaskWorker_Subsystem).
 *
 * The game thread's hold on the thread is platform/platform_worker_thread.h
 * (one per App): startup has it start the thread, or not; it sorts what comes
 * back by subsystem, and stops the thread at the end of the session -- or loses it
 * if it dies, for every subsystem at once.
 *
 * Below that is the MAILBOX, one per platform: nothing here waits and
 * nothing is shared. The game thread posts a block and, later, takes one; a
 * block changes owner when it is posted and is never readable from two
 * threads at once. The thread on the other side runs the platform's worker
 * loop: on a native thread the same process's code with its own state, in
 * the browser a Web Worker with its own WebAssembly instance and memory.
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
 * platform_worker_thread.c is the only caller of the mailbox.
 *
 * THE ONE EXCEPTION to "nothing is shared" is the signal (platform_worker_share.h):
 * where the platform's chart says the thread takes one (platform_features.h), it does
 * a piece of work at once, in the game thread's own memory. The renderer uses it (the
 * owner, 2026-12-28). Engine work never shares.
 */

#include <stddef.h>
#include <stdint.h>

struct TaskWire;

/*
 * A SUBSYSTEM the platform's worker thread runs, registered with the
 * platform by its row (the rows are listed in platform_worker_host.c). Every
 * entry point is called on the worker thread, by the platform's loop:
 *
 *   start       at the thread's start: the subsystem's state, or NULL;
 *   stop        at the thread's end (not after a death: its state is then
 *               mid-step and is left);
 *   message     a block the game thread sent it (wire->channel = its
 *               channel); MOVES the block;
 *   turn        a turn of at most about `slice_us` (one step may run over):
 *               1 when it could still run now, 0 when it waits (a message,
 *               a store read);
 *   take_reply  a block for the game thread, or NULL.
 *
 * `channel` is the subsystem's number on the wire (the header's `channel`),
 * TORIPLATFORM_WORKER_CHANNEL_* in platform_worker_thread.h.
 */
struct ToriPlatform_WorkerSubsystem
{
    char const* name;
    int channel;
    void* (*start)(void);
    void (*stop)(void* state);
    void (*message)(
        void* state,
        struct TaskWire* wire);
    int (*turn)(
        void* state,
        uint64_t slice_us);
    struct TaskWire* (*take_reply)(void* state);
};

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
     * Admission keeps the peaks of what it holds within it. */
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
    struct TaskWire* wire,
    int size);

/* One wire block that has arrived, or NULL. The caller owns it (a
 * block of this side's heap, TaskWire_Free). Never waits. */
struct TaskWire*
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
