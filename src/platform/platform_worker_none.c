/*
 * A platform with no worker to give (a build without a thread library; no
 * lane selects it today: Windows has platform_worker_win32.c). The budget is
 * 0, so all work runs on the game thread and nothing below is ever reached.
 * See platform_worker.h.
 */
#include "platform/platform_worker.h"
#include "platform/platform_worker_share.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

void
Platform_Worker_Budget(struct Platform_WorkerBudget* out)
{
    assert(out);
    memset(out, 0, sizeof(*out));
}

struct Platform_Worker*
Platform_Worker_Start(size_t heap_bytes)
{
    (void)heap_bytes;
    assert(0 && "Platform_Worker_Start on a platform whose budget is 0");
    return NULL;
}

void
Platform_Worker_Post(
    struct Platform_Worker* worker,
    struct TaskWire* wire,
    int size)
{
    (void)worker;
    (void)wire;
    (void)size;
    assert(0 && "no worker on this platform");
}

struct TaskWire*
Platform_Worker_Take(struct Platform_Worker* worker)
{
    (void)worker;
    assert(0 && "no worker on this platform");
    return NULL;
}

int
Platform_Worker_State(struct Platform_Worker const* worker)
{
    (void)worker;
    return PLATFORM_WORKER_DEAD;
}

void
Platform_Worker_Stop(struct Platform_Worker* worker)
{
    assert(!worker);
    (void)worker;
}

void
Platform_Worker_Kill(struct Platform_Worker* worker)
{
    (void)worker;
    assert(0 && "no worker on this platform");
}

void
Platform_WorkerShare_Open(
    struct Platform_Worker* worker,
    void (*work)(void* argument),
    void* argument)
{
    (void)worker;
    (void)work;
    (void)argument;
    assert(0 && "no worker on this platform");
}

int
Platform_WorkerShare_Close(struct Platform_Worker* worker)
{
    (void)worker;
    assert(0 && "no worker on this platform");
    return 0;
}

void
Platform_WorkerShare_Yield(void)
{
}
