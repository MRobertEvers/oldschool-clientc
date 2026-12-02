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
 * (platform_worker_decode.c), then the task subsystem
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

#endif
