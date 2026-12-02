/*
 * A sound effect's load is a table load on the asset (parallel) queue; it
 * hands its render to a detached client on the deferred queue
 * (Task_Dat2SoundRender, engine/dat2/task_dat2_sound_load.c) and joins it, so
 * the render runs where a detached client's placement puts it
 * (taskworker/taskworker.h): inline in the deferred queue's slices, or on a
 * worker thread.
 *
 * Rendering an effect runs its FM program sample by sample: up to 7.9 ms of
 * processor time natively for one osrs242 effect (8787). Against the real
 * osrs242 cache, with the worker reading the stored effect itself, this
 * checks:
 *
 *   - a load (on the asset queue, as the table starts it) with no worker
 *     thread has its render inline in the deferred queue's slices: a long
 *     effect stops when its slice is spent, over several frames, and the
 *     render never steps on the asset queue;
 *   - the sound is resident once the load ends, and it is the one-call
 *     render's sound, byte for byte (ToriRS_SoundFromRSCache on the same
 *     record);
 *   - a short effect is resident at the end of the frame it was asked for
 *     (its render takes that frame's deferred slice);
 *   - THE LONGEST STEP, with every background slice already over when it is
 *     given (so each background step is one unit of work), in thread CPU
 *     time: the render's longest step, and the load's on the asset queue,
 *     stay under a bound that is a fraction of what the uncut work costs in
 *     THIS build;
 *   - a render on a WORKER THREAD lands the same sound;
 *   - G3: a cold effect under catch-up frames is played, not lost to its
 *     render, whether the detached render is inline in slices or on a thread
 *     (at the audio tick's deadline CacheProvider_SoundRenderFinish finishes
 *     an inline render under way, or for one on a thread renders it now from
 *     the persisted store with the direct code; the thread's answer is then
 *     discarded);
 *   - nothing is left on either queue.
 *
 *   make -C src test-sound-load
 */

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_sound_from_rscache.h"
#include "game/rs_audio.h"
#include "toridraw_scene.h"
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

/* The longest effect render in cache.osrs242 through the loader's own record
 * (after the trim), and three short ones. */
#define LONG_EFFECT 8787
static int const k_short_effects[] = { 2500, 2727, 3220 };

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

/* The test's own clock: one microsecond each time it is read. The render
 * reads it once per step to check its slice and the runner around each step,
 * so a slice of N on it is a budget of reads, the same in every build. */
static uint64_t g_reads_us = 1000000;

static uint64_t
read_count_now(void* data)
{
    (void)data;
    g_reads_us += 1;
    return g_reads_us;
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

/* The bounds a step is held to, as fractions of the uncut render of
 * LONG_EFFECT in the same build: before the cut that whole render was one
 * step of the asset queue (7.9 ms natively). Natively these are the 1.5 ms
 * and 1 ms a step was first held to. */
#define LONGEST_RENDER_STEP_DIVISOR 5
#define LONGEST_READ_STEP_DIVISOR 8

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
    struct RSCache_Dat2Disk* disk;
    struct PlatformX_IO* px;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct TaskWorker_Service* workers;
    /* May a detached load's render go to a worker thread? */
    int threads;
    uint64_t now_ms;
};

static int
lane_open_cache(
    struct Lane* lane,
    char const* root,
    char const* cache_name,
    char const* profile_name,
    uint64_t (*now)(void*))
{
    char path[1024];

    memset(lane, 0, sizeof(*lane));
    snprintf(path, sizeof(path), "%s/%s", root, cache_name);
    lane->disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !lane->disk )
    {
        printf("   SKIP %s: not present\n", path);
        return 0;
    }
    if( !RSCache_ProfileByName(profile_name, &lane->profile) )
        abort();
    RSCache_Dat2DiskSetProfile(lane->disk, &lane->profile);
    lane->px = PlatformX_IO_New();
    assert(lane->px);
    PlatformX_IO_InitDat2Disk(lane->px, lane->disk);
    runner_init(&lane->parallel, lane->px, TASK_RUNNER_ROLE_PARALLEL, now);
    runner_init(&lane->background, lane->px, TASK_RUNNER_ROLE_BACKGROUND, now);
    /* Measures every parallel step (longest_step_us) without naming any. */
    TaskProf_SetSlowTask(&lane->parallel, UINT64_MAX / 2);
    lane->bc = dat2_buildcache_new();
    lane->provider = dat2_buildcache_as_provider(lane->bc);
    /* As the game thread's owner does (cache_mounts.c). */
    CacheProvider_SetAudioLoads(lane->provider, Dat2_AudioLoadsThreaded());
    CacheProvider_SetProfile(lane->provider, &lane->profile);
    CacheProvider_SetAssetQueue(lane->provider, lane->parallel.queue);
    /* One runner: a load joins its compute half there (task_trigger.h). */
    ToriRS_TaskQueue_SetTriggers(lane->background.queue, ToriRS_TaskQueue_Triggers(lane->parallel.queue));
    CacheProvider_SetComputeQueue(lane->provider, lane->background.queue);
    /* As App_Init has it: the background queue is the deferred one, and
     * every batch names the worker service, whose store is this cache. */
    {
        struct TaskWorker_StoreConfig store;

        memset(&store, 0, sizeof(store));
        store.epoch = RSCACHE_EPOCH_DAT2;
        snprintf(store.dir, sizeof(store.dir), "%s", path);
        lane->workers = TaskWorker_ServiceNew(&store);
    }
    ToriRS_TaskQueue_SetDeferred(lane->background.queue);
    lane->parallel.io->workers = lane->workers;
    lane->background.io->workers = lane->workers;
    lane->now_ms = 1000;
    TaskWorker_ServicePump(lane->workers, lane->threads, lane->now_ms);
    return 1;
}

static int
lane_open(
    struct Lane* lane,
    char const* root,
    uint64_t (*now)(void*))
{
    return lane_open_cache(lane, root, "cache.osrs242", "osrs242", now);
}

static void
lane_close(struct Lane* lane)
{
    dat2_buildcache_free(lane->bc);
    runner_free(&lane->parallel);
    runner_free(&lane->background);
    TaskWorker_ServiceFree(lane->workers);
    PlatformX_IO_Free(lane->px);
    RSCache_Dat2DiskFree(lane->disk);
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

/* The one-call render of `id`'s record, as the asset queue used to make it. */
static struct ToriRS_Sound*
reference_sound(
    struct Lane* lane,
    int id)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* group = NULL;
    struct RSCache_SoundEffect* effect;
    struct ToriRS_Sound* sound;
    char* record;
    int size;

    archive = RSCache_Dat2DiskArchiveNewLoad(
        lane->disk, RSCache_Dat2DiskTableId(lane->disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), id);
    assert(archive);
    record = archive->data;
    size = archive->data_size;
    if( archive->file_count > 1 )
    {
        group = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        assert(group && group->file_count > 0);
        record = group->files[0];
        size = group->file_sizes[0];
    }
    effect = RSCache_SoundEffectNewDecode(&lane->profile, record, size);
    assert(effect);
    sound = ToriRS_SoundFromRSCache(&lane->profile, id, effect);
    RSCache_SoundEffectFree(effect);
    if( group )
        RSCache_FileListFree(group);
    RSCache_Dat2DiskArchiveFree(archive);
    return sound;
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

/* MODE A: the fake clock. A load of the long effect on the asset queue, as
 * the table starts it: its detached render client, with no worker thread,
 * renders inline in the deferred queue's slices, spread over frames, and
 * lands as the one-call render. With a worker thread: the same sound. */
static void
test_a_detached_render_is_sliced(
    char const* root,
    int threads)
{
    struct Lane lane;
    int frames = 0;
    int render_frames = 0;
    int render_on_asset_queue = 0;
    struct ToriRS_Sound* reference;

    printf("TEST: effect %d, its render: %s\n", LONG_EFFECT,
        threads ? "on a worker thread" : "inline, in slices of the deferred queue");
    if( !lane_open(&lane, root, fake_now) )
        return;
    lane.threads = threads;
    TaskWorker_ServicePump(lane.workers, lane.threads, ++lane.now_ms);
    ToriRS_TaskQueue_Add(lane.parallel.queue, CreateTask_SoundLoad(lane.provider, LONG_EFFECT));
    while( (lane.parallel.queue->head || lane.background.queue->head) && frames < 100000 )
    {
        int steps = 0;

        TaskWorker_ServicePump(lane.workers, lane.threads, ++lane.now_ms);
        (void)TaskRunner_PumpToStandstill(&lane.parallel, 1 << 20, &steps);
        if( queue_has(lane.parallel.queue, "Dat2SoundRender") )
            render_on_asset_queue = 1;
        if( queue_has(lane.background.queue, "Dat2SoundRender") )
            render_frames++;
        (void)TaskRunner_RunUntil(&lane.background, g_now_us + 2000);
        frames++;
        if( threads )
        {
            struct timespec ts = { 0, 200000 };
            nanosleep(&ts, NULL);
        }
    }
    CHECK(!lane.parallel.queue->head && !lane.background.queue->head, "work left after %d frames",
        frames);
    CHECK(!render_on_asset_queue, "the render was on the asset queue");
    if( threads )
        CHECK(TaskWorker_ServiceStats(lane.workers)->opens_thread == 1, "the render did not go to the thread");
    else
        CHECK(render_frames > 1, "the render was on the deferred queue for %d frame(s), not sliced",
            render_frames);
    reference = reference_sound(&lane, LONG_EFFECT);
    CHECK(CacheProvider_SoundHas(lane.provider, LONG_EFFECT), "the effect is not resident");
    CHECK(same_sound(CacheProvider_SoundGet(lane.provider, LONG_EFFECT), reference),
        "the sound is not the one-call render's");
    printf("   %d frame(s); the render on the deferred queue across %d\n", frames, render_frames);
    ToriRS_SoundFree(reference);
    lane_close(&lane);
}

/* A rev-727 recorded effect (an id the effects table does not carry, on the
 * lane that imports index 14's samples and setup 16000): the load hands its
 * Vorbis decode to TaskWorker_SampleDecode's client on the deferred queue,
 * inline or on the worker thread; the sound is the one-call decode's, the
 * longest (15645, 4.4 MB) in parts. */
static void
test_rev727_sample(
    char const* root,
    int threads)
{
    static int const ids[] = { 14969, 15645 };
    struct Lane lane;

    printf("TEST: rev-727 samples through the sound load (%s)\n", threads ? "worker thread allowed" : "inline");
    if( !lane_open_cache(&lane, root, "cache.osrs239.rs2012", "osrs239", fake_now) )
        return;
    lane.threads = threads;
    for( size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++ )
    {
        int frames = 0;
        struct RSCache_Dat2DiskArchive* sa;
        struct RSCache_Dat2DiskArchive* a;
        struct RSCache_VorbisSetup* setup;
        struct RSCache_AudioSample* sample;
        struct ToriRS_Sound* reference;
        struct ToriRS_Sound const* got;
        int const t = RSCache_Dat2DiskTableId(lane.disk, RSCACHE_DAT2_TABLE_MUSIC_SAMPLES);

        TaskWorker_ServicePump(lane.workers, lane.threads, ++lane.now_ms);
        ToriRS_TaskQueue_Add(lane.parallel.queue, CreateTask_SoundLoad(lane.provider, ids[i]));
        while( (lane.parallel.queue->head || lane.background.queue->head) && frames < 100000 )
        {
            frame(&lane, g_now_us + 2000);
            frames++;
            if( threads )
            {
                struct timespec ts = { 0, 200000 };
                nanosleep(&ts, NULL);
            }
        }
        sa = RSCache_Dat2DiskArchiveNewLoad(lane.disk, t, 16000);
        a = RSCache_Dat2DiskArchiveNewLoad(lane.disk, t, ids[i]);
        assert(sa);
        assert(a);
        setup = RSCache_VorbisSetupNewDecode(sa->data, sa->data_size);
        assert(setup);
        sample = RSCache_VorbisSampleNewDecode(setup, a->data, a->data_size);
        assert(sample);
        reference = ToriRS_SoundFromRSCacheSample(ids[i], sample);
        got = CacheProvider_SoundGet(lane.provider, ids[i]);
        CHECK(got && reference && got->sample_count == reference->sample_count &&
                  got->sample_rate == reference->sample_rate && got->loop_start == reference->loop_start &&
                  got->loop_end == reference->loop_end && got->ping_pong == reference->ping_pong && got->pcm16 &&
                  memcmp(got->pcm16, reference->pcm16, (size_t)reference->sample_count * sizeof(int16_t)) == 0,
            "rev-727 sample %d is not the one-call decode", ids[i]);
        printf("   sample %d: %d samples in %d frame(s), identical\n", ids[i], got ? got->sample_count : -1, frames);
        ToriRS_SoundFree(reference);
        RSCache_AudioSampleFree(sample);
        RSCache_VorbisSetupFree(setup);
        RSCache_Dat2DiskArchiveFree(sa);
        RSCache_Dat2DiskArchiveFree(a);
    }
    if( threads )
        CHECK(TaskWorker_ServiceStats(lane.workers)->opens_thread >= 2, "the decodes did not go to the thread");
    lane_close(&lane);
}

/* A short effect, asked for on the asset queue: its render takes that
 * frame's deferred slice, and it is resident at the end of the frame. */
static void
test_a_short_effect_lands_the_frame_it_is_read(char const* root)
{
    struct Lane lane;

    printf("TEST: a short effect is resident at the end of the frame it was asked for\n");
    if( !lane_open(&lane, root, read_count_now) )
        return;
    for( size_t i = 0; i < sizeof(k_short_effects) / sizeof(k_short_effects[0]); i++ )
    {
        int const id = k_short_effects[i];
        struct ToriRS_Sound* reference;

        ToriRS_TaskQueue_Add(lane.parallel.queue, CreateTask_SoundLoad(lane.provider, id));
        frame(&lane, read_count_now(NULL) + 2000);
        CHECK(CacheProvider_SoundHas(lane.provider, id), "effect %d is not resident after one frame", id);
        reference = reference_sound(&lane, id);
        CHECK(same_sound(CacheProvider_SoundGet(lane.provider, id), reference),
            "effect %d is not the one-call render's", id);
        ToriRS_SoundFree(reference);
        frame(&lane, read_count_now(NULL) + 2000);
        CHECK(!lane.parallel.queue->head && !lane.background.queue->head, "effect %d left work", id);
    }
    lane_close(&lane);
}

/* MODE B: every background slice already over when it is given, so each
 * background step is one unit; the runners measure the longest step. */
static void
test_the_longest_step(char const* root)
{
    struct Lane lane;
    int frames = 0;
    uint64_t whole_us = UINT64_MAX;

    printf("TEST: the longest step, effect %d (thread CPU time)\n", LONG_EFFECT);
    if( !lane_open(&lane, root, cpu_now) )
        return;
    /* What the uncut render costs in this build: the least of three, so one
     * interrupted run does not loosen the bound. */
    for( int i = 0; i < 3; i++ )
    {
        uint64_t const start = cpu_now(NULL);
        struct ToriRS_Sound* reference = reference_sound(&lane, LONG_EFFECT);
        uint64_t const spent = cpu_now(NULL) - start;
        ToriRS_SoundFree(reference);
        if( spent < whole_us )
            whole_us = spent;
    }
    /* The load on the asset queue; its render inline in the deferred
     * queue's slices. */
    ToriRS_TaskQueue_Add(lane.parallel.queue, CreateTask_SoundLoad(lane.provider, LONG_EFFECT));
    while( (lane.parallel.queue->head || lane.background.queue->head) && frames < 1000000 )
    {
        frame(&lane, cpu_now(NULL));
        frames++;
    }
    CHECK(CacheProvider_SoundHas(lane.provider, LONG_EFFECT), "the effect is not resident");
    printf("LONGEST STEP: the render (deferred queue) %.3f ms (%s), %d frames\n",
        (double)lane.background.prof.longest_step_us / 1000.0, lane.background.prof.longest_step_name, frames);
    printf("UNCUT RENDER: %.3f ms in this build; bound %.3f ms (the uncut render / %d)\n",
        (double)whole_us / 1000.0, (double)(whole_us / LONGEST_RENDER_STEP_DIVISOR) / 1000.0,
        LONGEST_RENDER_STEP_DIVISOR);
    CHECK(lane.background.prof.longest_step_us < whole_us / LONGEST_RENDER_STEP_DIVISOR,
        "a render step took %.3f ms (bound %.3f ms, the uncut render / %d)",
        (double)lane.background.prof.longest_step_us / 1000.0,
        (double)(whole_us / LONGEST_RENDER_STEP_DIVISOR) / 1000.0, LONGEST_RENDER_STEP_DIVISOR);
    /* The load itself, on the asset queue (pumped without a clock), only
     * reads and joins: none of the render is in its steps. */
    printf("LONGEST STEP: the load (asset queue) %.3f ms (%s)\n",
        (double)lane.parallel.prof.longest_step_us / 1000.0, lane.parallel.prof.longest_step_name);
    CHECK(lane.parallel.prof.longest_step_us < whole_us / LONGEST_READ_STEP_DIVISOR,
        "a load step took %.3f ms (bound %.3f ms, the uncut render / %d)",
        (double)lane.parallel.prof.longest_step_us / 1000.0,
        (double)(whole_us / LONGEST_READ_STEP_DIVISOR) / 1000.0, LONGEST_READ_STEP_DIVISOR);
    lane_close(&lane);
}


/*
 * G3: a cold effect under catch-up frames.
 *
 * The audio tick counts an effect down once a logic cycle and drops it ten
 * cycles past its moment if its clip is not resident (RS_AUDIO_LATE_LIMIT_
 * TICKS, the reference's `delays[i] >= -10`). The clip is read on the asset
 * queue and rendered on the background queue, one floor slice a frame. A
 * frame that runs late pays up to 5 cycles before its one floor (a page that
 * stalled, a tab woken from a throttle, a phone under load): the countdown
 * then runs 5 cycles per slice of render, and a long render loses the effect
 * to our own scheduling -- the reference's clip, read and rendered
 * synchronously, is resident on the tick it is asked for. r2-web's one
 * dropped effect ('rs_audio: dropping effect 357, 11 ticks late') came after
 * a 0.5 s gap in the page's frames.
 *
 * `cycles_per_frame` cycles, then one 2 ms floor slice of real processor
 * time, until the effect is played or dropped. Returns 1 played, 0 dropped.
 */
static int
cold_effect_under_frames(
    char const* root,
    int cycles_per_frame,
    int threads,
    int* out_frames)
{
    struct Lane lane;
    struct ToriDraw_Scene* scene;
    struct RS_Audio audio;
    struct ToriRS_AudioQueue queue;
    struct ToriRS_AudioCommand commands[TORIRS_AUDIO_QUEUE_MAX];
    int frames = 0;
    int played;

    if( !lane_open(&lane, root, cpu_now) )
        return -1;
    lane.threads = threads;
    TaskWorker_ServicePump(lane.workers, lane.threads, ++lane.now_ms);
    scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(scene);
    RS_Audio_Init(&audio);
    ToriRS_AudioQueue_Reset(&queue);
    /* The server's SYNTH_SOUND, and the load the audio tick's want starts:
     * a table load on the asset queue, its render on the deferred queue. */
    RS_Audio_Synth(&audio, LONG_EFFECT, 1, 0);
    ToriRS_TaskQueue_Add(lane.parallel.queue, CreateTask_SoundLoad(lane.provider, LONG_EFFECT));
    while( audio.count > 0 && frames < 500 )
    {
        for( int c = 0; c < cycles_per_frame && audio.count > 0; c++ )
        {
            RS_Audio_Tick(&audio, lane.provider, NULL, scene, NULL, 0, 0, 0, NULL, &queue);
            (void)ToriRS_AudioQueue_Drain(&queue, commands, TORIRS_AUDIO_QUEUE_MAX);
        }
        frame(&lane, cpu_now(NULL) + 2000);
        frames++;
    }
    played = audio.played;
    *out_frames = frames;
    /* Whatever is left of the load (a dropped effect leaves its render). */
    for( int f = 0; f < 1000 && (lane.parallel.queue->head || lane.background.queue->head); f++ )
        frame(&lane, cpu_now(NULL) + 2000);
    ToriDraw_SceneFree(scene);
    lane_close(&lane);
    return played > 0;
}

static void
test_a_cold_effect_under_catch_up_frames(
    char const* root,
    int threads)
{
    int frames = 0;
    int played;

    printf("TEST: a cold effect (%d), detached %s, under catch-up frames: played, not lost to the render (G3)\n",
        LONG_EFFECT, threads ? "on a worker thread" : "inline");
    played = cold_effect_under_frames(root, 1, threads, &frames);
    if( played < 0 )
        return;
    printf("   one cycle a frame: %s after %d frame(s)\n", played ? "played" : "DROPPED", frames);
    CHECK(played == 1, "the effect was dropped at one cycle a frame");
    played = cold_effect_under_frames(root, 5, threads, &frames);
    printf("   five cycles a frame: %s after %d frame(s)\n", played ? "played" : "DROPPED", frames);
    CHECK(played == 1, "the effect was dropped under catch-up frames (5 cycles to one 2 ms floor): its "
                       "render, not its read, was late");
}

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";

    test_a_detached_render_is_sliced(root, 0);
    test_a_detached_render_is_sliced(root, 1);
    test_rev727_sample(root, 0);
    test_rev727_sample(root, 1);
    test_a_short_effect_lands_the_frame_it_is_read(root);
    test_the_longest_step(root);
    test_a_cold_effect_under_catch_up_frames(root, 0);
    test_a_cold_effect_under_catch_up_frames(root, 1);
    if( g_failures )
    {
        printf("sound_load_split_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("sound_load_split_test: OK\n");
    return 0;
}
