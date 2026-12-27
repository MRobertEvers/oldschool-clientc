/*
 * The bridge between sealed tasks and the client's task queues: a task that
 * awaits one is unsliced where it is needed now and sliced elsewhere; detached
 * results land on the main queue in the order they were started, a newer one
 * for a target replacing the older; work on the worker comes back when the
 * worker may not be used, or when somebody cannot wait. The work is real sound
 * renders of cache.osrs242.
 *
 *   make -C src test-coop-bridge [COOP_ROOT=<directory>]
 */
#include "coop/bridge/coop_bridge.h"

#include "coop/kinds/coop_sound_render.h"
#include "coop/test/coop_test.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"

#include <assert.h>
#include <string.h>
#include <time.h>

/* A long render, and a short one. */
#define LONG_EFFECT 8787
#define SHORT_EFFECT 2500

struct Rig
{
    struct PlatformX_IO* px;
    struct TaskRunner main;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct ToriPlatform_WorkerThread* worker;
    struct CoopBridge* coop;
    int allowed;
    int landed[8];
    int landed_count;
};

static struct RSCache g_profile;
static struct RSCache_Dat2DiskArchive* g_long;
static struct RSCache_Dat2DiskArchive* g_short;

static uint64_t
now_us(void* user)
{
    struct timespec time;

    (void)user;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000u + (uint64_t)time.tv_nsec / 1000u;
}

static void
runner_open(
    struct Rig* rig,
    struct TaskRunner* runner,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = rig->px;
    runner->role = role;
    runner->parallel = role != TASK_RUNNER_ROLE_MAIN;
    TaskRunner_SetClock(runner, now_us, NULL);
}

static void
runner_close(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_IOBatch_Free(runner->io);
}

static void
land(
    void* user,
    struct CoopLanding const* landing)
{
    struct Rig* const rig = user;

    CHECK(landing->status == COOP_OK && landing->parcel, "a result lands");
    rig->landed[rig->landed_count++] = landing->arg;
}

static void
rig_open(
    struct Rig* rig,
    int allowed)
{
    memset(rig, 0, sizeof(*rig));
    rig->px = PlatformX_IO_New();
    runner_open(rig, &rig->main, TASK_RUNNER_ROLE_MAIN);
    runner_open(rig, &rig->parallel, TASK_RUNNER_ROLE_PARALLEL);
    runner_open(rig, &rig->background, TASK_RUNNER_ROLE_BACKGROUND);
    rig->worker = ToriPlatform_WorkerThread_New();
    rig->coop = CoopBridge_New(rig->background.queue, rig->parallel.queue, rig->worker);
    CoopBridge_SetLanding(rig->coop, rig->main.queue, land, rig);
    rig->allowed = allowed;
    CoopBridge_Pump(rig->coop, allowed);
}

static void
rig_close(struct Rig* rig)
{
    runner_close(&rig->main);
    runner_close(&rig->parallel);
    runner_close(&rig->background);
    CoopBridge_Free(rig->coop);
    ToriPlatform_WorkerThread_Free(rig->worker);
    PlatformX_IO_Free(rig->px);
}

/* A frame: the main queue, the drained one, then a 1 ms slice of the other. */
static void
frame(struct Rig* rig)
{
    struct timespec const nap = { 0, 100000 };
    int steps = 0;

    CoopBridge_Pump(rig->coop, rig->allowed);
    (void)TaskRunner_PumpToStandstill(&rig->main, 1 << 20, &steps);
    (void)TaskRunner_PumpToStandstill(&rig->parallel, 1 << 20, &steps);
    (void)TaskRunner_RunUntil(&rig->background, now_us(NULL) + 1000u);
    nanosleep(&nap, NULL);
}

static struct CoopParcel*
sound(struct RSCache_Dat2DiskArchive const* archive)
{
    return CoopSoundRender_In(&g_profile, archive->data, archive->data_size);
}

/* ---- a task that awaits ---------------------------------------------------- */

struct Awaiter
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CoopBridge* coop;
    struct CoopJob job;
    int* parts;
    int* steps;
};

static int
awaiter_run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct Awaiter* const self = (struct Awaiter*)task;
    struct CoopParcel* part;

    (void)io;
    ++*self->steps;
    PT_BEGIN(&self->pt);
    CoopJob_Start(self->coop, &self->task, &self->job, COOP_KIND_SOUND_RENDER, CoopSoundRender_Share(LONG_EFFECT),
        sound(g_long));
    for( ;; )
    {
        COOP_AWAIT_PART(&self->pt, &self->job);
        part = CoopJob_TakePart(&self->job);
        if( !part )
            break;
        ++*self->parts;
        CoopParcel_Free(part);
    }
    PT_END(&self->pt);
}

static void
awaiter_free(struct ToriRS_Task* task)
{
    CoopJob_End(&((struct Awaiter*)task)->job);
    ToriMem_Free(ToriMem_Assets(), task);
}

static struct ToriRS_TaskVTable k_awaiter = { .run = awaiter_run, .free = awaiter_free };

static void
add_awaiter(
    struct Rig* rig,
    struct ToriRS_TaskQueue* queue,
    int* parts,
    int* steps)
{
    struct Awaiter* const self = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*self));

    self->task.vtable = &k_awaiter;
    strcpy(self->task.name, "Awaiter");
    self->coop = rig->coop;
    self->parts = parts;
    self->steps = steps;
    PT_INIT(&self->pt);
    ToriRS_TaskQueue_Add(queue, &self->task);
}

static void
test_await(void)
{
    struct Rig rig;
    int parts[2] = { 0 };
    int steps[2] = { 0 };
    int pumped = 0;
    int frames = 0;

    rig_open(&rig, 1);
    add_awaiter(&rig, rig.main.queue, &parts[0], &steps[0]);
    (void)TaskRunner_PumpToStandstill(&rig.main, 1 << 20, &pumped);
    CHECK(parts[0] == 1 && steps[0] == 1 && !rig.main.queue->head, "on the main queue: done on the spot");
    CHECK(CoopBridge_Stats(rig.coop).here == 1, "here, whatever the worker could do");
    rig_close(&rig);

    rig_open(&rig, 0);
    add_awaiter(&rig, rig.parallel.queue, &parts[1], &steps[1]);
    add_awaiter(&rig, rig.parallel.queue, &parts[1], &steps[1]);
    while( rig.parallel.queue->head && frames++ < 10000 )
        frame(&rig);
    CHECK(parts[1] == 2 && steps[1] == 4, "two awaiters, each stepped at its start and at its part");
    CHECK(CoopBridge_Stats(rig.coop).here == 1, "of one render");
    CHECK(frames > 2, "which is sliced");
    /* Freed while it waits: its work is let go. */
    add_awaiter(&rig, rig.parallel.queue, &parts[1], &steps[1]);
    frame(&rig);
    rig_close(&rig);
    CHECK(parts[1] == 2, "nothing more came");
}

static void
test_finish_now(void)
{
    struct Rig rig;
    int parts = 0;
    int steps = 0;

    for( int allowed = 0; allowed < 2; allowed++ )
    {
        parts = 0;
        rig_open(&rig, allowed);
        CHECK(!CoopBridge_FinishNow(rig.coop, COOP_KIND_SOUND_RENDER, CoopSoundRender_Share(LONG_EFFECT)),
            "nothing is under way");
        add_awaiter(&rig, rig.parallel.queue, &parts, &steps);
        {
            int pumped = 0;
            (void)TaskRunner_PumpToStandstill(&rig.parallel, 1 << 20, &pumped);
        }
        CHECK(parts == 0 && CoopBridge_Stats(rig.coop).worker == allowed, "under way, here or on the worker");
        CHECK(CoopBridge_FinishNow(rig.coop, COOP_KIND_SOUND_RENDER, CoopSoundRender_Share(LONG_EFFECT)), "finished");
        CHECK(parts == 1 && !rig.parallel.queue->head, "and its awaiter has run to its end");
        for( int i = 0; i < 20; i++ )
            frame(&rig);
        CHECK(parts == 1, "the worker's own answer is not taken twice");
        rig_close(&rig);
    }
}

/* ---- detached --------------------------------------------------------------- */

static void
detach(
    struct Rig* rig,
    struct RSCache_Dat2DiskArchive const* archive,
    uint64_t target,
    int arg)
{
    CoopBridge_Detach(rig->coop, COOP_KIND_SOUND_RENDER, 0, sound(archive), COOP_SCOPE_ROOT, target, 0, arg);
}

static void
test_detach(void)
{
    for( int allowed = 0; allowed < 2; allowed++ )
    {
        struct Rig rig;

        rig_open(&rig, allowed);
        detach(&rig, g_long, 1, 10);
        detach(&rig, g_short, 2, 20);
        detach(&rig, g_long, 3, 30);
        detach(&rig, g_short, 3, 31);
        for( int i = 0; i < 10000 && rig.landed_count < 3; i++ )
        {
            /* The run locks with work on the worker: it comes back. */
            if( i == 1 )
                rig.allowed = 0;
            frame(&rig);
        }
        for( int i = 0; i < 20; i++ )
            frame(&rig);
        CHECK(rig.landed_count == 3, "three targets, three results");
        CHECK(rig.landed[0] + rig.landed[1] + rig.landed[2] == 61, "the newest for each target");
        CHECK(!allowed || CoopBridge_Stats(rig.coop).worker > 0, "the worker was used");
        CHECK(!rig.main.queue->head && !rig.background.queue->head, "nothing is left queued");
        detach(&rig, g_long, 4, 40);
        rig_close(&rig);
    }
}

int
main(
    int argc,
    char** argv)
{
    char path[1024];
    struct RSCache_Dat2Disk* disk;

    snprintf(path, sizeof(path), "%s/cache.osrs242", argc > 1 ? argv[1] : "..");
    disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !disk )
    {
        printf("%s is needed\n", path);
        return 2;
    }
    if( !RSCache_ProfileByName("osrs242", &g_profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, &g_profile);
    g_long = RSCache_Dat2DiskArchiveNewLoad(
        disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), LONG_EFFECT);
    g_short = RSCache_Dat2DiskArchiveNewLoad(
        disk, RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_SOUND_EFFECTS), SHORT_EFFECT);
    assert(g_long);
    assert(g_short);
    test_await();
    test_finish_now();
    test_detach();
    RSCache_Dat2DiskArchiveFree(g_long);
    RSCache_Dat2DiskArchiveFree(g_short);
    RSCache_Dat2DiskFree(disk);
    return test_end("coop_bridge");
}
