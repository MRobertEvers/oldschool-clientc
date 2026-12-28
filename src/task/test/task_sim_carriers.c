#include "task/test/task_sim_carriers.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <pthread.h>
#include <string.h>

/* The other side's copy; this side's is overwritten first. */
static struct CoopMsg
crossed(struct CoopMsg msg)
{
    if( msg.parcel )
    {
        struct CoopParcel* const theirs = CoopParcel_Copy(msg.parcel);

        assert(msg.parcel->holders == 1u);
        memset(msg.parcel + 1, 0xDB, msg.parcel->size - sizeof(*msg.parcel));
        CoopParcel_Free(msg.parcel);
        msg.parcel = theirs;
    }
    return msg;
}

/* ---- shuffled ------------------------------------------------------------ */

struct ShuffledLoop
{
    struct CoopLoop loop;
    struct CoopPort in;
    struct CoopPort out;
    int dead;
};

struct Shuffled
{
    struct CoopCarrier carrier;
    struct ShuffledLoop loops[COOP_KINDS_MAX];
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
    struct CoopCarrier* carrier,
    struct CoopMsg msg)
{
    struct ShuffledLoop* const to = &((struct Shuffled*)carrier)->loops[msg.loop];

    if( to->dead )
        CoopParcel_Free(msg.parcel);
    else
        CoopPort_Put(&to->in, crossed(msg));
}

static int
shuffled_take(
    struct CoopCarrier* carrier,
    int* loop,
    struct CoopMsg* msg)
{
    struct Shuffled* const self = (struct Shuffled*)carrier;

    for( int i = 1; i <= carrier->workers; i++ )
        if( CoopPort_Take(&self->loops[i].out, msg) )
        {
            *loop = i;
            return 1;
        }
    return 0;
}

static int
shuffled_alive(
    struct CoopCarrier* carrier,
    int loop)
{
    return !((struct Shuffled*)carrier)->loops[loop].dead;
}

struct CoopCarrier*
SimShuffled_New(
    int workers,
    struct CoopSealedKind const* kinds,
    int kind_count,
    uint32_t seed)
{
    struct Shuffled* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->carrier = (struct CoopCarrier){ workers, shuffled_send, shuffled_take, shuffled_alive };
    self->random = seed * 7919u + 1u;
    for( int i = 1; i <= workers; i++ )
        CoopLoop_Init(&self->loops[i].loop, kinds, kind_count, 4096);
    return &self->carrier;
}

void
SimShuffled_Go(struct CoopCarrier* carrier)
{
    struct Shuffled* const self = (struct Shuffled*)carrier;

    for( int n = (int)draw(self, 40); n > 0; n-- )
    {
        struct ShuffledLoop* const at = &self->loops[1u + draw(self, (uint32_t)carrier->workers)];
        struct CoopMsg msg;
        struct CoopRun* run;

        if( at->dead )
            continue;
        if( draw(self, 2) && CoopPort_Take(&at->in, &msg) )
            CoopLoop_Take(&at->loop, msg);
        run = CoopLoop_Next(&at->loop, 0, draw(self, 4));
        if( run && draw(self, 4) )
            CoopLoop_Step(&at->loop, run);
        if( draw(self, 2) && CoopPort_Take(&at->loop.out, &msg) )
            CoopPort_Put(&at->out, crossed(msg));
    }
}

void
SimShuffled_Kill(
    struct CoopCarrier* carrier,
    int loop)
{
    struct ShuffledLoop* const at = &((struct Shuffled*)carrier)->loops[loop];

    at->dead = 1;
    CoopLoop_Clear(&at->loop);
    CoopPort_Clear(&at->in);
}

void
SimShuffled_Free(struct CoopCarrier* carrier)
{
    struct Shuffled* const self = (struct Shuffled*)carrier;

    for( int i = 1; i <= carrier->workers; i++ )
    {
        CoopLoop_Clear(&self->loops[i].loop);
        CoopPort_Clear(&self->loops[i].in);
        CoopPort_Clear(&self->loops[i].out);
    }
    ToriMem_Free(ToriMem_Assets(), self);
}

/* ---- threads ------------------------------------------------------------- */

struct Worker
{
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    struct CoopPort in;
    struct CoopPort out;
    int stop;
    int joined;
    struct CoopLoop loop;
};

struct Threads
{
    struct CoopCarrier carrier;
    struct Worker workers[COOP_KINDS_MAX];
};

/* The whole of a worker: take what came, run a unit, hand on what it left. */
static void*
worker_main(void* arg)
{
    struct Worker* const self = arg;
    struct CoopRun* run = NULL;
    struct CoopMsg msg;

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
        while( CoopPort_Take(&self->in, &msg) )
            CoopLoop_Take(&self->loop, msg);
        pthread_mutex_unlock(&self->lock);
        run = CoopLoop_Next(&self->loop, 0, 0);
        if( run )
            CoopLoop_Step(&self->loop, run);
        pthread_mutex_lock(&self->lock);
        while( CoopPort_Take(&self->loop.out, &msg) )
            CoopPort_Put(&self->out, crossed(msg));
        pthread_mutex_unlock(&self->lock);
        run = CoopLoop_Next(&self->loop, 0, 0);
    }
    CoopLoop_Clear(&self->loop);
    ToriMem_ThreadExit();
    return NULL;
}

static void
threads_send(
    struct CoopCarrier* carrier,
    struct CoopMsg msg)
{
    struct Worker* const to = &((struct Threads*)carrier)->workers[msg.loop];

    msg = crossed(msg);
    pthread_mutex_lock(&to->lock);
    if( to->stop )
        CoopParcel_Free(msg.parcel);
    else
        CoopPort_Put(&to->in, msg);
    pthread_cond_signal(&to->wake);
    pthread_mutex_unlock(&to->lock);
}

static int
threads_take(
    struct CoopCarrier* carrier,
    int* loop,
    struct CoopMsg* msg)
{
    struct Threads* const self = (struct Threads*)carrier;
    int got = 0;

    for( int i = 1; i <= carrier->workers && !got; i++ )
    {
        pthread_mutex_lock(&self->workers[i].lock);
        got = CoopPort_Take(&self->workers[i].out, msg);
        pthread_mutex_unlock(&self->workers[i].lock);
        *loop = i;
    }
    return got;
}

static int
threads_alive(
    struct CoopCarrier* carrier,
    int loop)
{
    return !((struct Threads*)carrier)->workers[loop].joined;
}

struct CoopCarrier*
SimThreads_New(
    int workers,
    struct CoopSealedKind const* kinds,
    int kind_count)
{
    struct Threads* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    assert(self);
    self->carrier = (struct CoopCarrier){ workers, threads_send, threads_take, threads_alive };
    for( int i = 1; i <= workers; i++ )
    {
        struct Worker* const at = &self->workers[i];

        pthread_mutex_init(&at->lock, NULL);
        pthread_cond_init(&at->wake, NULL);
        CoopLoop_Init(&at->loop, kinds, kind_count, 4096);
        pthread_create(&at->thread, NULL, worker_main, at);
    }
    return &self->carrier;
}

void
SimThreads_Kill(
    struct CoopCarrier* carrier,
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
SimThreads_Free(struct CoopCarrier* carrier)
{
    struct Threads* const self = (struct Threads*)carrier;

    for( int i = 1; i <= carrier->workers; i++ )
    {
        SimThreads_Kill(carrier, i);
        CoopPort_Clear(&self->workers[i].in);
        CoopPort_Clear(&self->workers[i].out);
        pthread_cond_destroy(&self->workers[i].wake);
        pthread_mutex_destroy(&self->workers[i].lock);
    }
    ToriMem_Free(ToriMem_Assets(), self);
}
