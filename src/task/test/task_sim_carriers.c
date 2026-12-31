#include "task/test/task_sim_carriers.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <pthread.h>
#include <string.h>

/* The other side's copy; this side's is overwritten first. */
static struct TaskMsg
crossed(struct TaskMsg msg)
{
    if( msg.parcel )
    {
        struct TaskParcel* const theirs = TaskParcel_Copy(msg.parcel);

        assert(msg.parcel->holders == 1u);
        memset(msg.parcel + 1, 0xDB, msg.parcel->size - sizeof(*msg.parcel));
        TaskParcel_Free(msg.parcel);
        msg.parcel = theirs;
    }
    return msg;
}

/* ---- shuffled ------------------------------------------------------------ */

struct ShuffledLoop
{
    struct TaskLoop loop;
    struct TaskPort in;
    struct TaskPort out;
    int dead;
};

struct Shuffled
{
    struct TaskCarrier carrier;
    struct ShuffledLoop loops[TASK_KINDS_MAX];
    uint32_t random;
};

static uint32_t
draw(
    struct Shuffled* self,
    uint32_t below)
{
    self->random = self->random * 1664525u + 1013904223u;
    return (self->random >> 12) % below;
}

static void
shuffled_send(
    struct TaskCarrier* carrier,
    struct TaskMsg msg)
{
    struct ShuffledLoop* const to = &((struct Shuffled*)carrier)->loops[msg.loop];

    if( to->dead )
        TaskParcel_Free(msg.parcel);
    else
        TaskPort_Put(&to->in, crossed(msg));
}

static int
shuffled_take(
    struct TaskCarrier* carrier,
    int* loop,
    struct TaskMsg* msg)
{
    struct Shuffled* const self = (struct Shuffled*)carrier;

    for( int i = 1; i <= carrier->workers; i++ )
        if( TaskPort_Take(&self->loops[i].out, msg) )
        {
            *loop = i;
            return 1;
        }
    return 0;
}

static int
shuffled_alive(
    struct TaskCarrier* carrier,
    int loop)
{
    return !((struct Shuffled*)carrier)->loops[loop].dead;
}

struct TaskCarrier*
SimShuffled_New(
    int workers,
    struct TaskSealedKind const* kinds,
    int kind_count,
    uint32_t seed)
{
    struct Shuffled* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->carrier = (struct TaskCarrier){ workers, shuffled_send, shuffled_take, shuffled_alive };
    self->random = seed * 7919u + 1u;
    for( int i = 1; i <= workers; i++ )
        TaskLoop_Init(&self->loops[i].loop, kinds, kind_count, 4096);
    return &self->carrier;
}

void
SimShuffled_Go(struct TaskCarrier* carrier)
{
    struct Shuffled* const self = (struct Shuffled*)carrier;

    for( int n = (int)draw(self, 40); n > 0; n-- )
    {
        struct ShuffledLoop* const at = &self->loops[1u + draw(self, (uint32_t)carrier->workers)];
        struct TaskMsg msg;
        struct TaskRun* run;

        if( at->dead )
            continue;
        if( draw(self, 2) && TaskPort_Take(&at->in, &msg) )
            TaskLoop_Take(&at->loop, msg);
        run = TaskLoop_Next(&at->loop, 0, draw(self, 4));
        if( run && draw(self, 4) )
            TaskLoop_Step(&at->loop, run);
        if( draw(self, 2) && TaskPort_Take(&at->loop.out, &msg) )
            TaskPort_Put(&at->out, crossed(msg));
    }
}

void
SimShuffled_Kill(
    struct TaskCarrier* carrier,
    int loop)
{
    struct ShuffledLoop* const at = &((struct Shuffled*)carrier)->loops[loop];

    at->dead = 1;
    TaskLoop_Clear(&at->loop);
    TaskPort_Clear(&at->in);
}

void
SimShuffled_Free(struct TaskCarrier* carrier)
{
    struct Shuffled* const self = (struct Shuffled*)carrier;

    for( int i = 1; i <= carrier->workers; i++ )
    {
        TaskLoop_Clear(&self->loops[i].loop);
        TaskPort_Clear(&self->loops[i].in);
        TaskPort_Clear(&self->loops[i].out);
    }
    ToriMem_Free(ToriMem_Assets(), self);
}

/* ---- threads ------------------------------------------------------------- */

struct Worker
{
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    struct TaskPort in;
    struct TaskPort out;
    int stop;
    int joined;
    struct TaskLoop loop;
};

struct Threads
{
    struct TaskCarrier carrier;
    struct Worker workers[TASK_KINDS_MAX];
};

/* The whole of a worker: take what came, run a unit, hand on what it left. */
static void*
worker_main(void* arg)
{
    struct Worker* const self = arg;
    struct TaskRun* run = NULL;
    struct TaskMsg msg;

    for( ;; )
    {
        pthread_mutex_lock(&self->lock);
        while( !self->stop && !run && self->in.count == 0 )
            pthread_cond_wait(&self->wake, &self->lock);
        if( self->stop )
        {
            pthread_mutex_unlock(&self->lock);
            break;
        }
        while( TaskPort_Take(&self->in, &msg) )
            TaskLoop_Take(&self->loop, msg);
        pthread_mutex_unlock(&self->lock);
        run = TaskLoop_Next(&self->loop, 0, 0);
        if( run )
            TaskLoop_Step(&self->loop, run);
        pthread_mutex_lock(&self->lock);
        while( TaskPort_Take(&self->loop.out, &msg) )
            TaskPort_Put(&self->out, crossed(msg));
        pthread_mutex_unlock(&self->lock);
        run = TaskLoop_Next(&self->loop, 0, 0);
    }
    TaskLoop_Clear(&self->loop);
    ToriMem_ThreadExit();
    return NULL;
}

static void
threads_send(
    struct TaskCarrier* carrier,
    struct TaskMsg msg)
{
    struct Worker* const to = &((struct Threads*)carrier)->workers[msg.loop];

    msg = crossed(msg);
    pthread_mutex_lock(&to->lock);
    if( to->stop )
        TaskParcel_Free(msg.parcel);
    else
        TaskPort_Put(&to->in, msg);
    pthread_cond_signal(&to->wake);
    pthread_mutex_unlock(&to->lock);
}

static int
threads_take(
    struct TaskCarrier* carrier,
    int* loop,
    struct TaskMsg* msg)
{
    struct Threads* const self = (struct Threads*)carrier;
    int got = 0;

    for( int i = 1; i <= carrier->workers && !got; i++ )
    {
        pthread_mutex_lock(&self->workers[i].lock);
        got = TaskPort_Take(&self->workers[i].out, msg);
        pthread_mutex_unlock(&self->workers[i].lock);
        *loop = i;
    }
    return got;
}

static int
threads_alive(
    struct TaskCarrier* carrier,
    int loop)
{
    return !((struct Threads*)carrier)->workers[loop].joined;
}

struct TaskCarrier*
SimThreads_New(
    int workers,
    struct TaskSealedKind const* kinds,
    int kind_count)
{
    struct Threads* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->carrier = (struct TaskCarrier){ workers, threads_send, threads_take, threads_alive };
    for( int i = 1; i <= workers; i++ )
    {
        struct Worker* const at = &self->workers[i];

        pthread_mutex_init(&at->lock, NULL);
        pthread_cond_init(&at->wake, NULL);
        TaskLoop_Init(&at->loop, kinds, kind_count, 4096);
        pthread_create(&at->thread, NULL, worker_main, at);
    }
    return &self->carrier;
}

void
SimThreads_Kill(
    struct TaskCarrier* carrier,
    int loop)
{
    struct Worker* const at = &((struct Threads*)carrier)->workers[loop];

    if( at->joined )
        return;
    pthread_mutex_lock(&at->lock);
    at->stop = 1;
    pthread_cond_signal(&at->wake);
    pthread_mutex_unlock(&at->lock);
    pthread_join(at->thread, NULL);
    at->joined = 1;
}

void
SimThreads_Free(struct TaskCarrier* carrier)
{
    struct Threads* const self = (struct Threads*)carrier;

    for( int i = 1; i <= carrier->workers; i++ )
    {
        SimThreads_Kill(carrier, i);
        TaskPort_Clear(&self->workers[i].in);
        TaskPort_Clear(&self->workers[i].out);
        pthread_cond_destroy(&self->workers[i].wake);
        pthread_mutex_destroy(&self->workers[i].lock);
    }
    ToriMem_Free(ToriMem_Assets(), self);
}
