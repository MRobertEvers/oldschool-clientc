/*
 * THE PLATFORM'S WORKER LOOP: what the platform runs on its worker thread
 * (see platform_worker_host.h). It starts every registered subsystem when the
 * thread starts, routes each block to the subsystem its `channel` names,
 * gives each a turn, and collects their replies.
 */
#include "platform/platform_worker_host.h"

#include "mem/torirs_mem.h"
#include "platform/platform_worker.h"
#include "platform/platform_worker_thread.h"
#include "taskworker/taskworker.h"

#include <assert.h>

/* THE REGISTERED SUBSYSTEMS, in turn order: the IO subsystem first (its
 * commands are small and bounded, and what the game thread's next frames
 * may need), then the task subsystem (a slice per hosted worker half). */
extern struct ToriPlatform_WorkerSubsystem const ToriPlatform_WorkerDecode_Subsystem;
extern struct ToriPlatform_WorkerSubsystem const TaskWorker_Subsystem;

static struct ToriPlatform_WorkerSubsystem const* const k_subsystems[] = {
    &ToriPlatform_WorkerDecode_Subsystem,
    &TaskWorker_Subsystem,
};
#define SUBSYSTEM_COUNT ((int)(sizeof(k_subsystems) / sizeof(k_subsystems[0])))

/* The slice a subsystem's turn is given. */
#define HOST_TURN_SLICE_US TASKWORKER_TURN_SLICE_US

struct ToriPlatform_WorkerHost
{
    void* state[SUBSYSTEM_COUNT];
};

static int
host_subsystem_for(int channel)
{
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
        if( k_subsystems[i]->channel == channel )
            return i;
    return -1;
}

struct ToriPlatform_WorkerHost*
ToriPlatform_WorkerHost_New(void)
{
    struct ToriPlatform_WorkerHost* host = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*host));

    assert(host);
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
    {
        assert(k_subsystems[i]->channel >= 0);
        assert(k_subsystems[i]->channel < TORIPLATFORM_WORKER_CHANNEL_COUNT);
        host->state[i] = k_subsystems[i]->start();
    }
    return host;
}

void
ToriPlatform_WorkerHost_Free(struct ToriPlatform_WorkerHost* host)
{
    if( !host )
        return;
    for( int i = SUBSYSTEM_COUNT - 1; i >= 0; i-- )
        k_subsystems[i]->stop(host->state[i]);
    ToriMem_Free(ToriMem_Assets(), host);
}

void
ToriPlatform_WorkerHost_Message(
    struct ToriPlatform_WorkerHost* host,
    struct TaskWorker_Wire* wire)
{
    int at;

    assert(host);
    assert(wire);
    at = host_subsystem_for(wire->channel);
    /* The game thread sends only on a registered subsystem's channel. */
    assert(at >= 0);
    k_subsystems[at]->message(host->state[at], wire);
}

int
ToriPlatform_WorkerHost_Turn(struct ToriPlatform_WorkerHost* host)
{
    int busy = 0;

    assert(host);
    /* Every subsystem a turn of one slice each, in order. A command of the
     * IO subsystem that arrives during the task subsystem's turn waits for
     * the end of that turn: at most a slice per hosted half plus the one
     * step that crosses its slice. */
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
        busy |= k_subsystems[i]->turn(host->state[i], HOST_TURN_SLICE_US);
    return busy;
}

struct TaskWorker_Wire*
ToriPlatform_WorkerHost_TakeReply(struct ToriPlatform_WorkerHost* host)
{
    assert(host);
    for( int i = 0; i < SUBSYSTEM_COUNT; i++ )
    {
        struct TaskWorker_Wire* wire = k_subsystems[i]->take_reply(host->state[i]);

        if( wire )
        {
            wire->channel = k_subsystems[i]->channel;
            return wire;
        }
    }
    return NULL;
}

void*
ToriPlatform_WorkerHost_State(
    struct ToriPlatform_WorkerHost* host,
    int channel)
{
    int at;

    assert(host);
    at = host_subsystem_for(channel);
    assert(at >= 0);
    return host->state[at];
}
