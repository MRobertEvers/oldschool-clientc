#include "gr_pool.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>

struct GrSeat
{
    struct GrPool* pool;
    int index;
    pthread_t thread;
};

struct GrPool
{
    int count;
    struct GrSeat seats[TORIDRAW_FRAME_WORKERS_MAX];
    /** Bumped to start a frame; `left` counts threads still in it. */
    atomic_int round, left;
    atomic_bool quit;
    void (*work)(void*, int);
    void* argument;
};

static void
wait_a_little(int* spins)
{
    if( ++*spins > 50000 )
        sched_yield();
#if defined(__aarch64__)
    __asm__ volatile("yield");
#elif defined(__x86_64__)
    __asm__ volatile("pause");
#endif
}

static void*
seat_run(void* argument)
{
    struct GrSeat* const seat = argument;
    struct GrPool* const pool = seat->pool;
    int seen = 0;
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
    for( ;; )
    {
        int spins = 0;
        while( atomic_load_explicit(&pool->round, memory_order_acquire) == seen )
            wait_a_little(&spins);
        seen++;
        if( atomic_load(&pool->quit) )
            return NULL;
        pool->work(pool->argument, seat->index);
        atomic_fetch_sub_explicit(&pool->left, 1, memory_order_release);
    }
}

struct GrPool*
gr_pool_new(int count)
{
    struct GrPool* const pool = calloc(1, sizeof(*pool));
    assert(pool);
    assert(count > 0);
    assert(count <= TORIDRAW_FRAME_WORKERS_MAX);
    pool->count = count;
    for( int i = 1; i < count; i++ )
    {
        int failed;
        pool->seats[i].pool = pool;
        pool->seats[i].index = i;
        failed = pthread_create(&pool->seats[i].thread, NULL, seat_run, &pool->seats[i]);
        assert(!failed);
        (void)failed;
    }
    return pool;
}

void
gr_pool_free(struct GrPool* pool)
{
    if( !pool )
        return;
    atomic_store(&pool->quit, true);
    atomic_fetch_add_explicit(&pool->round, 1, memory_order_release);
    for( int i = 1; i < pool->count; i++ )
        pthread_join(pool->seats[i].thread, NULL);
    free(pool);
}

static void
pool_run(void* self, void (*work)(void*, int), void* argument)
{
    struct GrPool* const pool = self;
    int spins = 0;
    pool->work = work;
    pool->argument = argument;
    atomic_store_explicit(&pool->left, pool->count - 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&pool->round, 1, memory_order_release);
    work(argument, 0);
    while( atomic_load_explicit(&pool->left, memory_order_acquire) > 0 )
        wait_a_little(&spins);
}

static void
pool_yield(void* self)
{
    (void)self;
    sched_yield();
}

struct ToriDraw_FrameWorkers
gr_pool_workers(struct GrPool* pool)
{
    assert(pool);
    return (struct ToriDraw_FrameWorkers){
        .count = pool->count,
        .run = pool_run,
        .yield = pool_yield,
        .pool = pool,
    };
}
