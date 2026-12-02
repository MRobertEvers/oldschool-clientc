/*
 * The worker thread's end: the channels it serves. See platform_worker_host.h.
 */
#include "platform/platform_worker_host.h"

#include "mem/torirs_mem.h"
#include "platform/platform_worker_thread.h"
#include "taskworker/taskworker.h"

#include <assert.h>

struct ToriPlatform_WorkerHost
{
    /* TORIPLATFORM_WORKER_CHANNEL_TASKS */
    struct TaskWorker_Program* program;
};

struct ToriPlatform_WorkerHost*
ToriPlatform_WorkerHost_New(void)
{
    struct ToriPlatform_WorkerHost* host = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*host));

    assert(host);
    host->program = TaskWorker_ProgramNew();
    return host;
}

void
ToriPlatform_WorkerHost_Free(struct ToriPlatform_WorkerHost* host)
{
    if( !host )
        return;
    TaskWorker_ProgramFree(host->program);
    ToriMem_Free(ToriMem_Assets(), host);
}

void
ToriPlatform_WorkerHost_Message(
    struct ToriPlatform_WorkerHost* host,
    struct TaskWorker_Wire* wire)
{
    assert(host);
    assert(wire);
    assert(wire->channel == TORIPLATFORM_WORKER_CHANNEL_TASKS);
    TaskWorker_ProgramMessage(host->program, wire);
}

int
ToriPlatform_WorkerHost_Turn(struct ToriPlatform_WorkerHost* host)
{
    assert(host);
    return TaskWorker_ProgramTurn(host->program, TASKWORKER_TURN_SLICE_US);
}

struct TaskWorker_Wire*
ToriPlatform_WorkerHost_TakeReply(struct ToriPlatform_WorkerHost* host)
{
    struct TaskWorker_Wire* wire;

    assert(host);
    wire = TaskWorker_ProgramTakeReply(host->program);
    if( wire )
        wire->channel = TORIPLATFORM_WORKER_CHANNEL_TASKS;
    return wire;
}

struct TaskWorker_Program*
ToriPlatform_WorkerHost_Program(struct ToriPlatform_WorkerHost* host)
{
    assert(host);
    return host->program;
}
