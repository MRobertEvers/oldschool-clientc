/*
 * A dat1 sound effect's load is a table load on the asset (parallel) queue:
 * it trims the bank's record, encodes it and hands it to a detached client
 * on the deferred queue (Task_Dat1SoundRender,
 * engine/dat1/task_dat1_sound_load.c), as the dat2 load does
 * (engine/dat2/test/sound_load_split_test.c), so the render runs where a
 * detached client's placement puts it.
 *
 * The bank behind every dat1 effect (`sounds.dat`) is decoded once. Against
 * the real cache254.lostcity this checks:
 *
 *   - the longest effect, its render with no worker thread, is rendered
 *     inline in the deferred queue's slices (several frames), and the render
 *     never steps on the asset queue; on a worker thread, the same sound;
 *   - every effect the bank holds is resident once its load ends, and it is the one-call render's sound,
 *     byte for byte, with the same lead-in (ToriRS_SoundFromRSCache on a bank
 *     decoded apart): the record's encode and decode lose nothing;
 *   - with every slice already over when it is given, the render does at
 *     most two units of work (TORIRS_SOUND_RENDER_STEP_SAMPLES each) per
 *     step, for every effect: a count, not a clock;
 *   - nothing is left on either queue.
 *
 *   make -C src test-dat1-sound-load
 */

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "engine/cache_provider.h"
#include "engine/dat1/dat1_buildcache.h"
#include "engine/dat1/dat1_tasks.h"
#include "engine/torirs_sound_from_rscache.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"
#include "taskworker/taskworker.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* A clock that moves 1 ms each time it is read: every slice check finds its
 * slice spent. */
static uint64_t g_now_us = 1000000;

static uint64_t
fake_now(void* data)
{
    (void)data;
    g_now_us += 1000;
    return g_now_us;
}

/* This thread's processor time, us. */
static uint64_t
cpu_now(void* data)
{
    struct timespec ts;

    (void)data;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int
queue_has(
    struct ToriRS_TaskQueue const* queue,
    char const* name)
{
    for( struct ToriRS_Task const* t = queue->head; t; t = t->next )
        if( strcmp(t->name, name) == 0 )
            return 1;
    return 0;
}

static void
runner_init(
    struct TaskRunner* runner,
    struct PlatformX_IO* px,
    int role,
    uint64_t (*now)(void*))
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = px;
    runner->role = role;
    runner->parallel = 1;
    TaskRunner_SetClock(runner, now, NULL);
}

static void
runner_free(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_IOBatch_Free(runner->io);
}

struct Lane
{
    struct RSCache profile;
    struct RSCache_Dat1Disk* disk;
    struct PlatformX_IO* px;
    struct Dat1BuildCache* bc;
    struct CacheProvider* provider;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct TaskWorker_Service* workers;
    int threads;
    uint64_t now_ms;
};

static int
lane_open(
    struct Lane* lane,
    char const* root,
    uint64_t (*now)(void*))
{
    char path[1024];

    memset(lane, 0, sizeof(*lane));
    snprintf(path, sizeof(path), "%s/cache254.lostcity", root);
    lane->disk = RSCache_Dat1DiskNewFromDirectory(path);
    if( !lane->disk )
    {
        printf("   SKIP %s: not present\n", path);
        return 0;
    }
    if( !RSCache_ProfileByName("lc254", &lane->profile) )
        abort();
    lane->px = PlatformX_IO_New();
    assert(lane->px);
    PlatformX_IO_InitDat1Disk(lane->px, lane->disk);
    runner_init(&lane->parallel, lane->px, TASK_RUNNER_ROLE_PARALLEL, now);
    runner_init(&lane->background, lane->px, TASK_RUNNER_ROLE_BACKGROUND, now);
    /* Measures every parallel step (longest_step_us) without naming any. */
    TaskProf_SetSlowTask(&lane->parallel, UINT64_MAX / 2);
    lane->bc = dat1_buildcache_new();
    lane->provider = dat1_buildcache_as_provider(lane->bc);
    /* As the game thread's owner does (cache_mounts.c). */
    CacheProvider_SetAudioLoads(lane->provider, Dat1_AudioLoadsThreaded());
    CacheProvider_SetProfile(lane->provider, &lane->profile);
    CacheProvider_SetAssetQueue(lane->provider, lane->parallel.queue);
    /* One runner: a load joins its compute half there (task_trigger.h). */
    ToriRS_TaskQueue_SetTriggers(lane->background.queue, ToriRS_TaskQueue_Triggers(lane->parallel.queue));
    CacheProvider_SetComputeQueue(lane->provider, lane->background.queue);
    /* As App_Init has it: the deferred queue, and the worker service (a dat1
     * store has no per-record address: the loader sends the record). */
    {
        struct TaskWorker_StoreConfig store;

        memset(&store, 0, sizeof(store));
        store.epoch = RSCACHE_EPOCH_DAT1;
        lane->workers = TaskWorker_ServiceNew(&store);
    }
    ToriRS_TaskQueue_SetDeferred(lane->background.queue);
    lane->parallel.io->workers = lane->workers;
    lane->background.io->workers = lane->workers;
    lane->now_ms = 1000;
    TaskWorker_ServicePump(lane->workers, 0, lane->now_ms);
    return 1;
}

static void
lane_close(struct Lane* lane)
{
    dat1_buildcache_free(lane->bc);
    runner_free(&lane->parallel);
    runner_free(&lane->background);
    TaskWorker_ServiceFree(lane->workers);
    PlatformX_IO_Free(lane->px);
    RSCache_Dat1DiskFree(lane->disk);
}

/* One frame, as App_RunOnce has it: the asset queue drained, then the
 * compute queue given a slice ending at `slice_end_us` on the lane's clock. */
static void
frame(
    struct Lane* lane,
    uint64_t slice_end_us)
{
    int steps = 0;

    TaskWorker_ServicePump(lane->workers, lane->threads, ++lane->now_ms);
    (void)TaskRunner_PumpToStandstill(&lane->parallel, 1 << 20, &steps);
    (void)TaskRunner_RunUntil(&lane->background, slice_end_us);
}

/* Load `id` through the provider until both queues are idle. */
static void
load(
    struct Lane* lane,
    int id)
{
    struct ToriRS_Task* task = CreateTask_SoundLoad(lane->provider, id);
    int frames = 0;

    if( !task )
        return;
    ToriRS_TaskQueue_Add(lane->parallel.queue, task);
    while( (lane->parallel.queue->head || lane->background.queue->head) && frames < 1000000 )
    {
        frame(lane, TaskRunner_Now(&lane->background) + 1000000);
        frames++;
    }
}

/* The bank, decoded apart from the provider's, by a second provider (`ref`):
 * the reference renders start from untrimmed records, as the provider's first
 * load of each does. A load of an id no bank holds decodes the bank and
 * renders nothing. The bank is `ref`'s. */
static struct RSCache_SoundBank*
reference_bank(struct Lane* ref)
{
    struct RSCache_SoundBank* bank;

    load(ref, 65000);
    bank = dat1_buildcache_get_sound_bank(ref->bc);
    assert(bank);
    assert(bank->count <= 65000);
    return bank;
}

static int
same_sound(
    struct ToriRS_Sound const* a,
    struct ToriRS_Sound const* b)
{
    return a && b && a->sample_count == b->sample_count && a->sample_rate == b->sample_rate &&
           a->loop_start == b->loop_start && a->loop_end == b->loop_end &&
           a->queue_delay == b->queue_delay && a->pcm && b->pcm &&
           memcmp(a->pcm, b->pcm, (size_t)a->sample_count) == 0;
}

/* The effect the bank holds with the longest render. */
static int
longest_effect(struct RSCache_SoundBank const* bank)
{
    int best = -1;
    int best_ms = -1;

    for( int id = 0; id < bank->count; id++ )
    {
        int ms;

        if( !bank->effects[id] )
            continue;
        ms = RSCache_SoundEffectDurationMs(bank->effects[id]);
        if( ms > best_ms )
        {
            best_ms = ms;
            best = id;
        }
    }
    return best;
}

/* MODE A: the fake clock. The longest effect, DETACHED: inline in slices over
 * frames with no worker thread, on the thread with one; the one-call render
 * either way. */
static void
test_a_detached_render(
    char const* root,
    int threads)
{
    struct Lane lane;
    struct Lane ref;
    struct RSCache_SoundBank* bank;
    struct ToriRS_Sound* reference;
    int frames = 0;
    int render_frames = 0;
    int ran_on_asset_queue = 0;
    int id;

    printf("TEST: the longest dat1 effect, its render: %s\n",
        threads ? "on a worker thread" : "inline, in slices of the deferred queue");
    if( !lane_open(&lane, root, fake_now) || !lane_open(&ref, root, fake_now) )
        return;
    bank = reference_bank(&ref);
    id = longest_effect(bank);
    assert(id >= 0);
    /* The bank first, so the frames below are the render's. */
    load(&lane, 65000);
    lane.threads = threads;
    ToriRS_TaskQueue_Add(lane.parallel.queue, CreateTask_SoundLoad(lane.provider, id));
    while( (lane.parallel.queue->head || lane.background.queue->head) && frames < 100000 )
    {
        int steps = 0;

        TaskWorker_ServicePump(lane.workers, lane.threads, ++lane.now_ms);
        (void)TaskRunner_PumpToStandstill(&lane.parallel, 1 << 20, &steps);
        if( queue_has(lane.parallel.queue, "Dat1SoundRender") )
            ran_on_asset_queue = 1;
        if( queue_has(lane.background.queue, "Dat1SoundRender") )
            render_frames++;
        (void)TaskRunner_RunUntil(&lane.background, g_now_us + 2000);
        frames++;
        if( threads )
        {
            struct timespec ts = { 0, 200000 };
            nanosleep(&ts, NULL);
        }
    }
    CHECK(!lane.parallel.queue->head && !lane.background.queue->head, "work left after %d frames", frames);
    CHECK(!ran_on_asset_queue, "the render was on the asset queue");
    if( threads )
        CHECK(TaskWorker_ServiceStats(lane.workers)->opens_thread == 1, "the render did not go to the thread");
    else
        CHECK(render_frames > 1, "effect %d's render was on the deferred queue for %d frame(s), not sliced", id,
            render_frames);
    reference = ToriRS_SoundFromRSCache(&lane.profile, id, bank->effects[id]);
    CHECK(CacheProvider_SoundHas(lane.provider, id), "effect %d is not resident", id);
    CHECK(same_sound(CacheProvider_SoundGet(lane.provider, id), reference),
        "effect %d is not the one-call render's", id);
    printf("   effect %d (%d ms): %d frame(s); the render on the deferred queue across %d\n", id,
        RSCache_SoundEffectDurationMs(bank->effects[id]), frames, render_frames);
    ToriRS_SoundFree(reference);
    lane_close(&ref);
    lane_close(&lane);
}

/* Every effect of the bank, through the loader, against the one-call render. */
static void
test_every_effect_is_the_one_call_render(char const* root)
{
    struct Lane lane;
    struct Lane ref;
    struct RSCache_SoundBank* bank;
    int effects = 0;
    int silent = 0;
    int differ = 0;

    printf("TEST: every dat1 effect through the loader is the one-call render, byte for byte\n");
    if( !lane_open(&lane, root, fake_now) || !lane_open(&ref, root, fake_now) )
        return;
    bank = reference_bank(&ref);
    for( int id = 0; id < bank->count; id++ )
    {
        struct ToriRS_Sound* reference;

        if( !bank->effects[id] )
            continue;
        effects++;
        load(&lane, id);
        reference = ToriRS_SoundFromRSCache(&lane.profile, id, bank->effects[id]);
        if( !reference )
        {
            silent++;
            CHECK(!CacheProvider_SoundHas(lane.provider, id), "silent effect %d is resident", id);
            continue;
        }
        if( !same_sound(CacheProvider_SoundGet(lane.provider, id), reference) )
        {
            if( differ < 5 )
                printf("   effect %d differs from the one-call render\n", id);
            differ++;
        }
        ToriRS_SoundFree(reference);
    }
    CHECK(effects > 0, "the bank holds no effect");
    CHECK(differ == 0, "%d of %d effects differ from the one-call render", differ, effects);
    CHECK(!lane.parallel.queue->head && !lane.background.queue->head, "work left");
    printf("   %d effects (%d silent), %d differ\n", effects, silent, differ);
    lane_close(&ref);
    lane_close(&lane);
}

/* How many units of work the render of `effect` is: the RSCache_SoundRenderStep
 * calls, of TORIRS_SOUND_RENDER_STEP_SAMPLES each, it takes to finish, from
 * the effect trimmed as the loader trims it. 0 for an effect with no audible
 * tone (no render). */
static int
render_units(
    struct RSCache const* profile,
    struct RSCache_SoundEffect* effect)
{
    struct RSCache_SoundRender* render;
    int units = 0;

    assert(profile);
    assert(effect);
    (void)RSCache_SoundEffectTrim(effect);
    render = RSCache_SoundRenderNew(profile, effect);
    if( !render )
        return 0;
    do
        units++;
    while( !RSCache_SoundRenderStep(render, TORIRS_SOUND_RENDER_STEP_SAMPLES) );
    RSCache_SoundRenderFree(render);
    return units;
}

/* The most units of work a render may do in one step of a spent slice: the
 * unit before its first ask of "is the slice over?", and the one after it,
 * because a task's first step in a pump is given one ask's grace
 * (task_runner.h, `slice.grace`) so that a task which asks before doing
 * anything still moves. */
#define RENDER_UNITS_PER_STEP 2

/* MODE B: every background slice already over when it is given, so the
 * render may do at most RENDER_UNITS_PER_STEP units of work
 * (TORIRS_SOUND_RENDER_STEP_SAMPLES samples, the slice asked after each) per
 * frame. Over every effect the bank holds, the frames the render steps in
 * cover its units at that rate: a render that stops asking whether the slice
 * is spent, or asks after more than a unit, finishes in fewer frames, and
 * fails here.
 *
 * This is a count, not a clock. It replaced a bound of 1 ms of thread CPU
 * time on the longest step, which a loaded machine broke (1.09 and 1.29 ms
 * in 2 of 4 runs at load ~20: macOS puts a busy machine's threads on its
 * efficiency cores) without anything having changed; the step's time is
 * still printed. What one unit costs is TORIRS_SOUND_RENDER_STEP_SAMPLES's
 * to state (engine/torirs_sound_from_rscache.h). */
static void
test_units_per_step(char const* root)
{
    struct Lane lane;
    struct Lane ref;
    struct RSCache_SoundBank* bank;
    uint64_t worst_step_us = 0;
    int worst_step_id = -1;
    int short_id = -1;
    int short_frames = 0;
    int short_units = 0;
    int shorts = 0;
    int most_units = 0;
    int most_units_id = -1;
    int most_units_frames = 0;

    printf("TEST: at most %d units of render work per step of the deferred queue, over every dat1 effect\n",
        RENDER_UNITS_PER_STEP);
    if( !lane_open(&lane, root, cpu_now) || !lane_open(&ref, root, cpu_now) )
        return;
    bank = reference_bank(&ref);
    /* The bank's one-time decode is a read of its own; take it first. */
    load(&lane, 65000);
    for( int id = 0; id < bank->count; id++ )
    {
        int frames = 0;
        int render_frames = 0;
        int units;

        if( !bank->effects[id] )
            continue;
        units = render_units(&ref.profile, bank->effects[id]);
        lane.background.prof.longest_step_us = 0;
        /* The load on the asset queue; its render inline in the deferred
         * queue's slices, each slice over when it is given. */
        ToriRS_TaskQueue_Add(lane.parallel.queue, CreateTask_SoundLoad(lane.provider, id));
        while( (lane.parallel.queue->head || lane.background.queue->head) && frames < 1000000 )
        {
            int steps = 0;

            /* frame(), with the render counted where it is about to step:
             * after the asset queue (which hands it over) and before the
             * deferred queue's slice. */
            TaskWorker_ServicePump(lane.workers, lane.threads, ++lane.now_ms);
            (void)TaskRunner_PumpToStandstill(&lane.parallel, 1 << 20, &steps);
            if( queue_has(lane.background.queue, "Dat1SoundRender") )
                render_frames++;
            (void)TaskRunner_RunUntil(&lane.background, cpu_now(NULL));
            frames++;
        }
        CHECK(CacheProvider_SoundHas(lane.provider, id) == (units > 0),
            "effect %d: resident %d, units %d", id, CacheProvider_SoundHas(lane.provider, id), units);
        if( render_frames * RENDER_UNITS_PER_STEP < units )
        {
            if( shorts == 0 )
            {
                short_id = id;
                short_frames = render_frames;
                short_units = units;
            }
            shorts++;
        }
        if( units > most_units )
        {
            most_units = units;
            most_units_id = id;
            most_units_frames = render_frames;
        }
        if( lane.background.prof.longest_step_us > worst_step_us )
        {
            worst_step_us = lane.background.prof.longest_step_us;
            worst_step_id = id;
        }
    }
    printf("   the most units: effect %d, %d unit(s) over %d frame(s) on the deferred queue\n",
        most_units_id, most_units, most_units_frames);
    printf("   the longest step (thread CPU time, not checked): %.3f ms (effect %d)\n",
        (double)worst_step_us / 1000.0, worst_step_id);
    CHECK(most_units > 2 * RENDER_UNITS_PER_STEP,
        "no effect's render is more than two steps of units: the check checks nothing");
    CHECK(shorts == 0,
        "%d effect(s) did more than %d units of work per step, first effect %d: %d unit(s) in %d frame(s)",
        shorts, RENDER_UNITS_PER_STEP, short_id, short_units, short_frames);
    lane_close(&ref);
    lane_close(&lane);
}

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";

    setvbuf(stdout, NULL, _IONBF, 0);
    test_a_detached_render(root, 0);
    test_a_detached_render(root, 1);
    test_every_effect_is_the_one_call_render(root);
    test_units_per_step(root);
    if( g_failures )
    {
        printf("dat1_sound_load_split_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("dat1_sound_load_split_test: OK\n");
    return 0;
}
