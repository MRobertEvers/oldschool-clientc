#ifndef PLATFORM_WORKER_THREAD_H
#define PLATFORM_WORKER_THREAD_H

/*
 * THE WORKER THREAD, THE GAME THREAD'S END: a platform facility with
 * CHANNELS.
 *
 * The platform gives the client (at most) one worker thread: a native thread
 * (platform_worker_pthread.c, platform_worker_win32.c) or a Web Worker
 * (platform_worker_web.js). This object is the game thread's hold on it. It
 * starts the thread when a channel first needs it, stops it when no channel
 * holds it, and sorts what comes back by channel. Each channel is a kind of
 * command the thread serves, with its own state on the far side
 * (platform_worker_host.c, the worker thread's end):
 *
 *   TORIPLATFORM_WORKER_CHANNEL_TASKS   the task runner's TaskWorker
 *        conversations (taskworker/taskworker.h): a Task talks to its worker
 *        half through awaited TaskWorker_X_Client* messages. Sent ONLY by
 *        the TaskWorker service (taskworker_threaded.c).
 *   TORIPLATFORM_WORKER_CHANNEL_IO      the platform IO harness's own
 *        commands -- decompress a stored archive -- with no task, pair or
 *        client in it (platform/platform_worker_decode.h). Sent ONLY by the
 *        game thread's IO executor (platform_x_io.c, platform_web_io.js).
 *
 * Who may post: only the channel's sender, above. What a channel posts is a
 * wire block (struct TaskWorker_Wire; the header's `channel` names it), MOVED
 * into the platform's mailbox; nothing is shared and nothing waits. The
 * worker's memory cap (PLATFORM_WORKER_HEAP_MAX, 128 MB) covers the whole
 * thread, every channel together.
 *
 * One per App (the App makes it and hands it to the service and the IO
 * executor); a TaskWorker service made without one (a test) makes its own.
 * Game thread only.
 */

#include "platform/platform_worker.h"

#include <stdint.h>

struct TaskWorker_Wire;

enum ToriPlatform_WorkerChannel
{
    TORIPLATFORM_WORKER_CHANNEL_TASKS = 0,
    TORIPLATFORM_WORKER_CHANNEL_IO = 1,
    TORIPLATFORM_WORKER_CHANNEL_COUNT
};

/* The thread is not running (never started, stopped, or lost). */
#define TORIPLATFORM_WORKER_THREAD_NONE (-1)

struct ToriPlatform_WorkerThread;

struct ToriPlatform_WorkerThread*
ToriPlatform_WorkerThread_New(void);

/* Stop it (if running) and free it. Accepts NULL. */
void
ToriPlatform_WorkerThread_Free(struct ToriPlatform_WorkerThread* thread);

/* What this device can spare (Platform_Worker_Budget, asked once). */
struct Platform_WorkerBudget const*
ToriPlatform_WorkerThread_Budget(struct ToriPlatform_WorkerThread* thread);

/*
 * `channel` needs the thread: running already, or started now with the
 * budget's heap. NULL when the device has none to give, the platform could
 * not start one, or it died earlier this session (it is never started again
 * then). `*generation` (may be NULL) is the thread's start count: a channel
 * whose far side keeps state sends its setup again when it changed.
 */
struct Platform_Worker*
ToriPlatform_WorkerThread_Acquire(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    uint32_t* generation);

/* `channel` no longer needs it: the thread stops when no channel does. */
void
ToriPlatform_WorkerThread_Release(
    struct ToriPlatform_WorkerThread* thread,
    int channel);

/* Does `channel` hold it now? */
int
ToriPlatform_WorkerThread_Held(
    struct ToriPlatform_WorkerThread const* thread,
    int channel);

/* Post one wire block on `channel` (which holds the thread). MOVES it. */
void
ToriPlatform_WorkerThread_Post(
    struct ToriPlatform_WorkerThread* thread,
    int channel,
    struct TaskWorker_Wire* wire);

/* One block `channel` was sent back, or NULL. The caller owns it. */
struct TaskWorker_Wire*
ToriPlatform_WorkerThread_Take(
    struct ToriPlatform_WorkerThread* thread,
    int channel);

/* PLATFORM_WORKER_STARTING / READY / DEAD, or TORIPLATFORM_WORKER_THREAD_NONE.
 * A thread seen DEAD is lost for the session. */
int
ToriPlatform_WorkerThread_State(struct ToriPlatform_WorkerThread* thread);

/* It died this session (no channel will get it again). */
int
ToriPlatform_WorkerThread_Lost(struct ToriPlatform_WorkerThread const* thread);

/* Test hook: the thread dies as a crash would (Platform_Worker_Kill). */
void
ToriPlatform_WorkerThread_Kill(struct ToriPlatform_WorkerThread* thread);

/* The run may use the thread this frame (not frame-locked): set by the App
 * once a frame (where it pumps the TaskWorker service), read by every
 * channel's sender. 1 until set. */
void
ToriPlatform_WorkerThread_SetAllowed(
    struct ToriPlatform_WorkerThread* thread,
    int allowed);

int
ToriPlatform_WorkerThread_Allowed(struct ToriPlatform_WorkerThread const* thread);

#endif
