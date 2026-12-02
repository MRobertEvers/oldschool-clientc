#ifndef PLATFORM_WORKER_HOST_H
#define PLATFORM_WORKER_HOST_H

/*
 * THE WORKER THREAD, THE WORKER'S END: what runs on the thread the platform
 * gives (platform_worker_pthread.c / platform_worker_win32.c call it from
 * their thread; the browser's worker module, taskworker_worker_main.c, from
 * its Web Worker). One host per thread. It serves every channel of
 * platform_worker_thread.h:
 *
 *   TASKS   the task runner's channel: a TaskWorker program (taskworker.h)
 *           hosting worker halves; its turn is a slice per half
 *           (TASKWORKER_TURN_SLICE_US).
 *   IO      the platform IO harness's commands (platform_worker_decode.h):
 *           each one small and bounded -- one stored archive read and
 *           decompressed.
 *
 * A message is routed by its wire header's `channel`; a reply carries its
 * channel back. Each turn serves the IO channel first (what is ready of its
 * commands, one at a time, within one slice) and then gives the task runner
 * its slice, so a long task step does not starve a command the game thread
 * is about to need, and a burst of commands does not starve a rebuild.
 * Everything the host holds is counted against the thread's cap
 * (ToriMem_WorkerCap, 128 MB), all channels together.
 */

#include <stdint.h>

struct TaskWorker_Wire;
struct TaskWorker_Program;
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

/* The task runner channel's program (the browser module's stats and store
 * replacement reach it here). */
struct TaskWorker_Program*
ToriPlatform_WorkerHost_Program(struct ToriPlatform_WorkerHost* host);

#endif
