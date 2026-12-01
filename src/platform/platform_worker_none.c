/*
 * A platform with no worker to give (Windows today: the client creates no
 * thread there, and XP has no condition variable; any build without a thread
 * library). The budget is 0, so every conversation runs inline and nothing
 * below is ever reached. See platform_worker.h.
 */
#include "platform/platform_worker.h"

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
    struct TaskWorker_Wire* wire,
    int size)
{
    (void)worker;
    (void)wire;
    (void)size;
    assert(0 && "no worker on this platform");
}

struct TaskWorker_Wire*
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
