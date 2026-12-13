/*
 * The world rebuild's worker half alone (taskworker/taskworker_world_rebuild.h):
 * the same conversation, scripted, for a list of scenes, once INLINE (the
 * client on a queue that is not deferred, so the open offers no thread) and
 * once on a WORKER THREAD (the client detached), and the parts compared byte
 * for byte. With `concurrent`, an inline conversation runs on this thread
 * while a thread one runs on the worker -- the two builds at once, which is
 * what ThreadSanitizer needs to see.
 *
 *   world_rebuild_worker_test <repo root> [concurrent | xtea] [zone_x,zone_z ...]
 *
 * Then, outside xtea, SUPERSEDE: a conversation let go with its BUILD out --
 * a REBUILD arriving while the worker builds the last one -- and another opened
 * at once, as app_world_job.c's cancel-and-restart does: once with the first on
 * the worker thread, once on this thread's serialized placement. The second
 * must get the thread (the first's room is not held for a world being thrown
 * away) and must not build beside the first: on 2026-12-03 it was refused the
 * thread, built here, and world_builder_build_begin asserted a second build in
 * the process.
 *
 * Needs <repo root>/cache.osrs242. `xtea`: cache.osrs231 instead, whose map locs
 * are encrypted, and one scene in three phases, each placement alike: no loc
 * key persisted (GATHERED lists the encrypted squares' scenery missing; the
 * client persists the keys it knows, Platform_IO_MapKeyPersist, and asks
 * again), the keys persisted (one round), and a wrong key persisted for one
 * square (its scenery FAILED, listed as failed, built without its locs). The facts the client would send (textures,
 * sequences) are fixed answers here, the same in both placements. Reports each
 * scene's parts, bytes, times and the process heap's high-water mark while the
 * worker held it.
 */
#include "engine/world_builder/scenery_element.h"
#include "asyncio.h"
#include "mem/torimem_rscache.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_map_keys.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"
#include "taskworker/taskworker.h"
#include "taskworker/taskworker_world_rebuild.h"
#include "engine/world_builder/world_builder.h"
#include "toridraw_element_id.h"
#include "toridraw_wire.h"
#include "world/world.h"
#include "world/world_wire.h"

#include <rscache.h>
#include <toridraw.h>

#include "xtea_config.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

static int g_failures;
/* The game thread's executor: the client's warm step persists through it. */
static struct PlatformX_IO* g_px;

/* The smallest headroom any scene left under its admission figure (bytes; the
 * figure less the worker's peak), and where: printed at the end. */
static int64_t g_worst_margin = INT64_MAX;
static int g_worst_x;
static int g_worst_z;

/* The worker's measured peak must be within the admission figure. */
#define CHECK_PEAK(peak, figure, x, z)                                                             \
    do                                                                                             \
    {                                                                                              \
        if( (int64_t)(figure) - (int64_t)(peak) < g_worst_margin )                                 \
        {                                                                                          \
            g_worst_margin = (int64_t)(figure) - (int64_t)(peak);                                  \
            g_worst_x = (x);                                                                       \
            g_worst_z = (z);                                                                       \
        }                                                                                          \
        if( (peak) > (figure) )                                                                    \
        {                                                                                          \
            printf("  FAIL: scene %d,%d held %zu bytes, past its admission figure %zu\n", (x), (z), \
                (size_t)(peak), (size_t)(figure));                                                 \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#if defined(WRW_SLIM)
/* The slim link (ThreadSanitizer): no platform executor -- nothing here
 * queues a game IO item; the worker half reads its own store. */
struct PlatformX_IO
{
    int unused;
};

void
PlatformX_IO_Pump(struct PlatformX_IO* px)
{
    (void)px;
}

int
PlatformX_IO_Process(
    struct PlatformX_IO* px,
    struct ToriRS_IOBatch* io)
{
    (void)px;
    ToriRS_IOBatch_Reset(io);
    return 0;
}
#endif

static size_t
heap_in_use(void)
{
#if defined(__APPLE__)
    malloc_statistics_t st;

    malloc_zone_statistics(NULL, &st);
    return st.size_in_use;
#else
    return 0;
#endif
}

struct Scene
{
    int zone_x;
    int zone_z;
};

struct Run
{
    int done;
    int freed;
    int placement;
    int part_count;
    /* Where the scene half begins in `parts` (its first part). */
    int scene_part_first;
    size_t scene_at;
    size_t bytes;
    uint8_t* parts;
    size_t parts_cap;
    double t_ms;
    double build_ms;
    int elements;
    size_t heap_peak;
    /* What the gather found, and (thread) the worker cap's peak. */
    int squares;
    int locs;
    int models;
    int placements;
    int model_faces;
    int placed_faces;
    size_t cap_peak;
    /* GATHER rounds after the first, the scenery the first GATHERED listed
     * missing, and the records the last one listed failed. */
    int rounds;
    int missing_first;
    int failed;
    /* Of them, squares' scenery (a key that does not decrypt it). */
    int failed_scenery;
    /* The worker cap's bytes once the conversation has ended: what the
     * program keeps between builds (its runner's caches). */
    size_t cap_live;
    /* SUPERSEDE: its BUILD is out (the client stops there and is let go). */
    int build_sent;
};

struct WrClient
{
    struct ToriRS_Task task;
    struct pt pt;
    struct TaskWorker_Client worker;
    struct Scene scene;
    struct RSCache profile;
    struct Run* run;
    int part;
    int texture_count;
    int seq_count;
    int32_t* textures;
    int32_t* seqs;
    uint64_t t0;
    /* SUPERSEDE: wait after sending BUILD for the test to let it go. */
    int stop_after_build;
};

static void*
start_block(struct WrClient* self)
{
    struct TaskWorker_WorldRebuildStart* st = TaskWorker_Threaded_BlockNew((int)sizeof(*st));
    int const pad = 104 / 16;
    int const sw_x = (self->scene.zone_x - pad) / 8;
    int const sw_z = (self->scene.zone_z - pad) / 8;
    int const ne_x = (self->scene.zone_x + pad) / 8;
    int const ne_z = (self->scene.zone_z + pad) / 8;

    st->profile = self->profile;
    RSCache_ProfileToWire(&st->profile); /* as app_world_job.c sends it */
    st->kind = WORLD_BUILD_CENTERZONE;
    st->zone_x = self->scene.zone_x;
    st->zone_z = self->scene.zone_z;
    st->scene_size = 104;
    /* TORIRS_REBUILD_TIMING: the half's gather and build lines. */
    st->timing = getenv("TORIRS_REBUILD_TIMING") != NULL;
    for( int x = sw_x; x <= ne_x; x++ )
        for( int z = sw_z; z <= ne_z; z++ )
        {
            st->chunks[st->chunk_count * 2] = x;
            st->chunks[st->chunk_count * 2 + 1] = z;
            st->chunk_count++;
        }
    for( int i = 1; i < 32; i++ )
        st->readbit[i] = (1 << i) - 1;
    return st;
}

static void*
facts_block(struct WrClient* self)
{
    struct TaskWorker_WorldRebuildFacts* head;
    struct TaskWorker_WorldRebuildTexture* t;
    struct TaskWorker_WorldRebuildSeq* s;

    head = TaskWorker_Threaded_BlockNew(
        (int)sizeof(*head) + self->texture_count * (int)sizeof(*t) + self->seq_count * (int)sizeof(*s));
    head->texture_count = self->texture_count;
    head->seq_count = self->seq_count;
    t = (struct TaskWorker_WorldRebuildTexture*)(head + 1);
    s = (struct TaskWorker_WorldRebuildSeq*)(t + self->texture_count);
    /* Fixed answers: every texture SD and present with no average, every
     * sequence absent (bound late, as the client's late bind does). */
    for( int i = 0; i < self->texture_count; i++ )
    {
        t[i].id = self->textures[i];
        t[i].present = 1;
        t[i].is_sd = 1;
        t[i].average_hsl = 0;
    }
    for( int i = 0; i < self->seq_count; i++ )
    {
        s[i].id = self->seqs[i];
        s[i].present = 0;
    }
    return head;
}

static void
keep_part(
    struct Run* run,
    void const* bytes,
    int size)
{
    if( run->bytes + (size_t)size > run->parts_cap )
    {
        run->parts_cap = (run->bytes + (size_t)size) * 2;
        run->parts = realloc(run->parts, run->parts_cap);
        assert(run->parts);
    }
    memcpy(run->parts + run->bytes, bytes, (size_t)size);
    run->bytes += (size_t)size;
}

static int
WrClient_Run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct WrClient* self = (struct WrClient*)base;

    PT_BEGIN(&self->pt);
    self->t0 = TaskWorker_NowUs();
    /* A test service: a thread when one would take it, else the serialized
     * test placement -- never INLINE (that is the world job's own build). */
    assert(TaskWorker_ClientChoose(io, TASKWORKER_KIND_WORLD_REBUILD, 0) != TASKWORKER_IMPL_INLINE);
    TaskWorker_WorldRebuild_ClientOpen(io, &self->worker, start_block(self));
    self->run->placement = self->worker.impl;
    for( ;; )
    {
        TaskWorker_WorldRebuild_ClientGather(io, &self->worker);
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        {
            struct TaskWorker_WorldRebuildGatheredView view;

            TaskWorker_WorldRebuild_ClientGathered(&self->worker, &view);
            if( view.head.missing_count == 0 )
                break;
            /* A whole disk cache has every record but an encrypted square's
             * loc key the worker's store was not given: the client's warm
             * step persists the key it knows, and asks again. */
            if( self->run->rounds == 0 )
                self->run->missing_first = view.head.missing_count;
            for( int i = 0; i < view.head.missing_count; i++ )
            {
                int const id = view.missing[i * 2 + 1];

                assert(view.missing[i * 2] == TASKWORKER_WORLD_REBUILD_MISSING_MAP_SCENERY);
                assert(g_px);
                if( !PlatformX_IO_MapKeyPersist(g_px, id >> 16, id & 0xFFFF) )
                {
                    printf("  FAIL: square %d,%d listed missing, and the client knows no key\n", id >> 16, id & 0xFFFF);
                    g_failures++;
                }
            }
            self->run->rounds++;
            assert(self->run->rounds < 4 && "the store still lacks a key after it was persisted");
        }
    }
    {
        struct TaskWorker_WorldRebuildGatheredView view;

        TaskWorker_WorldRebuild_ClientGathered(&self->worker, &view);
        assert(view.head.missing_count == 0);
        self->run->failed = view.head.failed_count;
        for( int i = 0; i < view.head.failed_count; i++ )
            self->run->failed_scenery += view.failed[i * 2] == TASKWORKER_WORLD_REBUILD_MISSING_MAP_SCENERY;
        for( int i = 0; i < view.head.failed_count; i++ )
            printf("  failed: kind %d id %d (%d,%d)\n", view.failed[i * 2], view.failed[i * 2 + 1],
                view.failed[i * 2 + 1] >> 16, view.failed[i * 2 + 1] & 0xFFFF);
        self->run->squares = view.head.squares;
        self->run->locs = view.head.locs;
        self->run->models = view.head.models;
        self->run->placements = view.head.placements;
        self->run->model_faces = view.head.model_faces;
        self->run->placed_faces = view.head.placed_faces;
        /* The scene's own figure from here on (the client's step on
         * GATHERED): it must fit. */
        if( !TaskWorker_Threaded_Readmit(&self->worker, TaskWorker_WorldRebuild_PeakBytes(&view.head)) )
        {
            printf("  FAIL: the scene's admission figure did not fit\n");
            g_failures++;
        }
        self->texture_count = view.head.texture_count;
        self->seq_count = view.head.seq_count;
        self->textures = malloc(sizeof(int32_t) * (size_t)(self->texture_count + 1));
        self->seqs = malloc(sizeof(int32_t) * (size_t)(self->seq_count + 1));
        memcpy(self->textures, view.textures, sizeof(int32_t) * (size_t)self->texture_count);
        memcpy(self->seqs, view.seqs, sizeof(int32_t) * (size_t)self->seq_count);
    }
    TaskWorker_WorldRebuild_ClientBuild(io, &self->worker, facts_block(self));
    self->run->build_sent = 1;
    if( self->stop_after_build )
        for( ;; )
            PT_YIELD(&self->pt);
    TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
    {
        struct TaskWorker_WorldRebuildBuilt built;
        int32_t const* locs;

        TaskWorker_WorldRebuild_ClientBuilt(&self->worker, &built, &locs);
        self->run->part_count = built.part_count;
        self->run->scene_part_first = built.scene_part_first;
        self->run->build_ms = built.build_ms;
        self->run->elements = built.element_count;
    }
    for( self->part = 0; self->part < self->run->part_count; self->part++ )
    {
        TaskWorker_WorldRebuild_ClientPart(io, &self->worker, self->part);
        TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
        {
            int size;
            void const* bytes = TaskWorker_WorldRebuild_ClientPartBytes(&self->worker, &size);

            if( self->part == self->run->scene_part_first )
                self->run->scene_at = self->run->bytes;
            keep_part(self->run, bytes, size);
        }
    }
    TaskWorker_WorldRebuild_ClientDone(io, &self->worker);
    TASKWORKER_CLIENT_AWAIT(&self->task, &self->pt, io, &self->worker);
    self->run->t_ms = (double)(TaskWorker_NowUs() - self->t0) / 1000.0;
    self->run->done = 1;
    PT_END(&self->pt);
}

static void
WrClient_Free(struct ToriRS_Task* base)
{
    struct WrClient* self = (struct WrClient*)base;

    self->run->freed = 1;
    TaskWorker_ClientClose(&self->worker);
    free(self->textures);
    free(self->seqs);
    free(self);
}

static struct ToriRS_TaskVTable WrClient_VTable = { .run = WrClient_Run, .free = WrClient_Free };

static struct WrClient*
client_new(
    struct Scene scene,
    struct RSCache const* profile,
    struct Run* run)
{
    struct WrClient* self = calloc(1, sizeof(*self));

    self->task.vtable = &WrClient_VTable;
    strcpy(self->task.name, "WrTestClient");
    self->scene = scene;
    self->profile = *profile;
    self->run = run;
    PT_INIT(&self->pt);
    return self;
}

/* ---- the fixture: two queues, a service, the platform's executor ------------------ */

struct Fixture
{
    struct PlatformX_IO* px;
    struct TaskRunner attached;
    struct TaskRunner detached;
    struct TaskWorker_Service* service;
    struct RSCache profile;
    uint64_t now_ms;
};

static uint64_t
real_now_us(void* ud)
{
    (void)ud;
    return TaskWorker_NowUs();
}

static void
runner_init(
    struct TaskRunner* runner,
    struct Fixture* fx,
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = fx->px;
    runner->role = role;
    runner->parallel = 1;
    TaskRunner_SetClock(runner, real_now_us, NULL);
}

static void
sleep_us(int us)
{
    struct timespec ts = { 0, (long)us * 1000L };

    nanosleep(&ts, NULL);
}

/* Pump both queues until every run is freed. */
static void
fixture_run(
    struct Fixture* fx,
    struct Run** runs,
    int run_count,
    size_t heap_base)
{
    for( int pass = 0; pass < 2000000; pass++ )
    {
        int steps = 0;
        int all = 1;
        size_t const heap = heap_in_use();

        for( int i = 0; i < run_count; i++ )
        {
            if( heap > heap_base && heap - heap_base > runs[i]->heap_peak )
                runs[i]->heap_peak = heap - heap_base;
            all = all && runs[i]->freed;
        }
        if( all )
            return;
        TaskWorker_ServicePump(fx->service, 1, ++fx->now_ms);
        (void)TaskRunner_PumpToStandstill(&fx->attached, 1 << 20, &steps);
        (void)TaskRunner_RunUntil(&fx->detached, TaskWorker_NowUs() + 2000);
        sleep_us(100);
    }
    assert(0 && "a conversation never ended");
}

/*
 * SUPERSEDE: `first` is let go with its BUILD out and `second` opened in the
 * same step, as App_WorldJobSupersede cancels a job and starts the next. The
 * second must be given the worker thread and finish; the first's half is gone
 * before it (the worker reads the CLOSE before the OPEN).
 */
static void
supersede_check(
    struct Fixture* fx,
    struct Scene first,
    struct Scene second,
    int first_threaded)
{
    struct Run a;
    struct Run b;
    struct Run* both[2] = { &a, &b };
    struct ToriRS_TaskQueue* const queue = first_threaded ? fx->detached.queue : fx->attached.queue;
    struct WrClient* ca;
    int pass;

    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    ca = client_new(first, &fx->profile, &a);
    ca->stop_after_build = 1;
    ToriRS_TaskQueue_Add(queue, &ca->task);
    for( pass = 0; pass < 2000000 && !a.build_sent; pass++ )
    {
        int steps = 0;

        TaskWorker_ServicePump(fx->service, 1, ++fx->now_ms);
        (void)TaskRunner_PumpToStandstill(&fx->attached, 1 << 20, &steps);
        (void)TaskRunner_RunUntil(&fx->detached, TaskWorker_NowUs() + 2000);
        sleep_us(100);
    }
    assert(a.build_sent && "the first conversation never sent BUILD");
    /* Let the worker take the BUILD and start building before the cancel. */
    for( pass = 0; pass < 50; pass++ )
    {
        TaskWorker_ServicePump(fx->service, 1, ++fx->now_ms);
        sleep_us(200);
    }
    ToriRS_TaskQueue_Remove(queue, &ca->task);
    ToriRS_TaskQueue_Add(fx->detached.queue, &client_new(second, &fx->profile, &b)->task);
    fixture_run(fx, both, 2, heap_in_use());
    printf("supersede (%s first): %d,%d let go with BUILD out, then %d,%d: placement %s, elements %d, %s\n",
        first_threaded ? "thread" : "serialized", first.zone_x, first.zone_z, second.zone_x, second.zone_z,
        b.placement == TASKWORKER_IMPL_THREADED ? "thread" : "NOT THE THREAD", b.elements, b.done ? "done" : "NOT DONE");
    if( b.placement != TASKWORKER_IMPL_THREADED || !b.done || b.elements <= 0 || a.done )
    {
        printf("  FAIL: supersede: the next conversation did not get the thread and finish\n");
        g_failures++;
    }
    free(a.parts);
    free(b.parts);
}

static void
run_free(struct Run* run)
{
    free(run->parts);
    memset(run, 0, sizeof(*run));
}

/* ---- xtea: an encrypted cache's loc keys through the worker's store ---------------- */

enum XteaPhase
{
    XTEA_NOKEY = 0,
    XTEA_KEYED,
    XTEA_BADKEY,
    XTEA_PHASES
};

static char const* const k_xtea_phase_names[XTEA_PHASES] = { "no key persisted", "keys persisted",
    "a wrong key persisted" };

/* The square whose key the BADKEY phase spoils (inside the test scene). */
#define XTEA_BAD_X 50
#define XTEA_BAD_Z 50

/* The persisted key store as `phase` wants it for `scene`'s squares. */
static void
xtea_prepare(
    char const* keys_file,
    struct Scene scene,
    int phase)
{
    int32_t const bad[4] = { 0x01020304, 0x05060708, 0x090a0b0c, 0x0d0e0f10 };
    int const pad = 104 / 16;

    for( int x = (scene.zone_x - pad) / 8; x <= (scene.zone_x + pad) / 8; x++ )
        for( int z = (scene.zone_z - pad) / 8; z <= (scene.zone_z + pad) / 8; z++ )
        {
            if( phase == XTEA_NOKEY )
                assert(ToriPlatform_MapKeys_FileWrite(keys_file, ToriPlatform_MapKeys_Square(x, z), NULL) == 1);
            else
                (void)PlatformX_IO_MapKeyPersist(g_px, x, z);
        }
    if( phase == XTEA_BADKEY )
        assert(ToriPlatform_MapKeys_FileWrite(keys_file, ToriPlatform_MapKeys_Square(XTEA_BAD_X, XTEA_BAD_Z), bad) == 1);
}

/* The game thread's read of a run's scene half (World_WireSceneGet) into a
 * World of the same window, its elements renumbered as a live scene would
 * (every index moved on by 7: a reader's scene never hands out the writer's
 * own), summarised (World_SceneSummaryOf). What a swap installs: the scenery a
 * click picks and the minimap's ground (logs/taskq/painter_nocopy/
 * WEB_MINIMAP_BLACK.md: the bytes were identical while both were broken). */
/* The game thread's remap table, as a scene that numbers every element 7
 * higher would build it (the writer's element index -> the reader's). */
static int const*
read_remap_table(void)
{
    static int table[TORIDRAW_SCENE_MAX_ELEMENTS];
    static int built;

    if( !built )
    {
        for( int i = 0; i < TORIDRAW_SCENE_MAX_ELEMENTS; i++ )
            table[i] = i + 7 < TORIDRAW_SCENE_MAX_ELEMENTS ? i + 7 : -1;
        built = 1;
    }
    return table;
}

static void
read_scene_half(
    struct Run const* run,
    struct World_SceneSummary* out)
{
    struct ToriDraw_WireIn in;
    struct ToriDraw_WireIn peek;
    struct World* world;
    int window[9];
    int scene_size;

    assert(run->scene_at > 0u);
    assert(run->scene_at < run->bytes);
    ToriDraw_WireIn(&in, run->parts + run->scene_at, run->bytes - run->scene_at);
    {
        int const kind = ToriDraw_WireGetI32(&in);
        assert(kind == 2 && "the scene half");
        (void)kind;
    }
    peek = in;
    for( int i = 0; i < 9; i++ )
        window[i] = ToriDraw_WireGetI32(&peek);
    scene_size = window[8];
    world = World_New();
    /* The centre zone the base tile came from (World_ResetScene's inverse). */
    World_ResetScene(world, window[0] / 8 + scene_size / 16, window[1] / 8 + scene_size / 16, scene_size);
    World_WireSceneGet(&in, world);
    /* The bridge's half: this scene's elements, each scenery in its slot. The
     * area sounds' ids are not summarised, so none are attached. */
    SceneryElement_WireRemap(world, read_remap_table(), TORIDRAW_SCENE_MAX_ELEMENTS);
    World_SceneSummaryOf(world, out);
    out->scenery_pickable = SceneryElement_PickableCount(world);
    World_Free(world);
}

static void
check_read_scenes(
    struct Run const* inl,
    struct Run const* thr,
    int zone_x,
    int zone_z)
{
    struct World_SceneSummary a;
    struct World_SceneSummary b;

    read_scene_half(inl, &a);
    read_scene_half(thr, &b);
    printf("  read back %d,%d: scenery %d pickable %d (thread %d/%d), minimap ground %d underlay %d (thread %d/%d)\n",
        zone_x, zone_z, a.scenery, a.scenery_pickable, b.scenery, b.scenery_pickable, a.minimap_ground,
        a.minimap_underlay, b.minimap_ground, b.minimap_underlay);
    if( a.scenery_pickable != a.scenery || b.scenery_pickable != b.scenery )
    {
        printf("  FAIL: scene %d,%d: scenery a click cannot pick after the read\n", zone_x, zone_z);
        g_failures++;
    }
    if( a.minimap_underlay <= 0 || b.minimap_underlay <= 0 )
    {
        printf("  FAIL: scene %d,%d: a minimap with no ground colour\n", zone_x, zone_z);
        g_failures++;
    }
    if( memcmp(&a, &b, sizeof(a)) != 0 )
    {
        printf("  FAIL: scene %d,%d: the threaded world read back differs from the inline one\n", zone_x, zone_z);
        g_failures++;
    }
}

int
main(
    int argc,
    char** argv)
{
    struct Fixture fx;
    struct TaskWorker_StoreConfig config;
    struct RSCache_Dat2Disk* disk;
    char cache_dir[1024];
    char keys[1100];
    int concurrent = 0;
    int xtea = 0;
    char const* cache_name = "osrs242";
    char derived[1100];
    char keys_file[1400];
    struct Run xtea_keyed;
    int first_scene = 2;
    /* Ten-plus scenes: walks and teleports of the recordings, Civitas illa
     * Fortis (the largest), dense towns, a dungeon, open land. */
    struct Scene scenes[64] = {
        { 210, 391 }, { 401, 428 }, { 396, 432 }, { 332, 412 }, { 173, 362 }, { 402, 400 },
        { 386, 431 }, { 445, 320 }, { 355, 379 }, { 323, 410 }, { 400, 450 }, { 380, 330 },
    };
    int scene_count = 12;

    if( argc < 2 )
    {
        fprintf(stderr, "usage: %s <repo root> [concurrent] [zone_x,zone_z ...]\n", argv[0]);
        return 2;
    }
    if( argc > 2 && strcmp(argv[2], "concurrent") == 0 )
    {
        concurrent = 1;
        first_scene = 3;
    }
    if( argc > 2 && strcmp(argv[2], "xtea") == 0 )
    {
        /* One scene around square 50,50, three phases (XTEA_*), each with a
         * fresh service: a worker provider that held a square's scenery would
         * not read its key again. The persisted store is a scratch
         * TORIRS_DERIVED_DIR: nothing is written beside the shared cache. */
        xtea = 1;
        first_scene = 3;
        cache_name = "osrs231";
        scene_count = XTEA_PHASES;
        for( int i = 0; i < XTEA_PHASES; i++ )
        {
            scenes[i].zone_x = 402;
            scenes[i].zone_z = 400;
        }
        snprintf(derived, sizeof(derived), "%s/wrw_xtea_%d", P_tmpdir, (int)getpid());
        snprintf(keys, sizeof(keys), "rm -rf '%s' && mkdir -p '%s'", derived, derived);
        if( system(keys) != 0 )
            abort();
        setenv("TORIRS_DERIVED_DIR", derived, 1);
    }
    if( argc > first_scene && !xtea )
    {
        scene_count = 0;
        for( int i = first_scene; i < argc && scene_count < 64; i++ )
            if( sscanf(argv[i], "%d,%d", &scenes[scene_count].zone_x, &scenes[scene_count].zone_z) == 2 )
                scene_count++;
    }

    ToriMem_Init();
    /* As the client (main.c): every library allocates through ToriMem, so the
     * worker cap counts what the half really holds. */
    ToriMem_InstallRSCache();
    ToriMem_InstallToriDraw();
    ToriMem_InstallHMap();
    ToriMem_InstallRSProt();
    ToriMem_InstallBZip();
    ToriMem_InstallTRSPK();
    snprintf(cache_dir, sizeof(cache_dir), "%s/cache.%s", argv[1], cache_name);
    memset(&fx, 0, sizeof(fx));
    memset(&xtea_keyed, 0, sizeof(xtea_keyed));
    if( !RSCache_ProfileByName(cache_name, &fx.profile) )
        abort();
    disk = RSCache_Dat2DiskNewFromDirectoryLazyTables(cache_dir);
    assert(disk && "cache.osrs242 is needed");
    RSCache_Dat2DiskSetProfile(disk, &fx.profile);
    snprintf(keys, sizeof(keys), "%s/xteas.json", cache_dir);
    (void)RSCache_XteaConfigLoadKeys(keys);
#if defined(WRW_SLIM)
    fx.px = calloc(1, sizeof(*fx.px));
    (void)disk;
#else
    fx.px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(fx.px, disk);
    /* xtea: the game thread's key store, the lane's key file, persisted to
     * the scratch derived directory (what the worker's executor reads). */
    if( xtea )
        PlatformX_IO_InitCacheId(
            fx.px, fx.profile.epoch, fx.profile.game, fx.profile.revision, fx.profile.quirks, cache_dir);
    g_px = fx.px;
#endif
    if( xtea )
    {
        assert(RSCache_MapLocsEncrypted(&fx.profile));
        if( !ToriPlatform_MapKeys_FilePath(cache_dir, keys_file, sizeof(keys_file)) )
            abort();
    }
    ToriDraw_Init();
    runner_init(&fx.attached, &fx, TASK_RUNNER_ROLE_PARALLEL);
    runner_init(&fx.detached, &fx, TASK_RUNNER_ROLE_BACKGROUND);
    ToriRS_TaskQueue_SetDeferred(fx.detached.queue);
    memset(&config, 0, sizeof(config));
    config.epoch = RSCACHE_EPOCH_DAT2;
    snprintf(config.dir, sizeof(config.dir), "%s", cache_dir);
    /* A TEST service: the attached client's conversation is the serialized
     * test placement (TASKWORKER_IMPL_TEST_SERIAL), the detached one's a
     * thread -- a real service would send the attached one to the world job's
     * own build, which this test does not link. */
    fx.service = TaskWorker_ServiceNewTest(&config);
    fx.attached.io->workers = fx.service;
    fx.detached.io->workers = fx.service;
    fx.now_ms = 1000;
    TaskWorker_ServicePump(fx.service, 1, fx.now_ms);

    for( int s = 0; s < scene_count; s++ )
    {
        struct Run inl;
        struct Run thr;
        struct Run* both[2] = { &inl, &thr };
        size_t base;

        memset(&inl, 0, sizeof(inl));
        memset(&thr, 0, sizeof(thr));
        if( concurrent )
        {
            /* Both at once: the thread's build beside this thread's. */
            base = heap_in_use();
            ToriRS_TaskQueue_Add(fx.detached.queue, &client_new(scenes[s], &fx.profile, &thr)->task);
            ToriRS_TaskQueue_Add(fx.attached.queue, &client_new(scenes[s], &fx.profile, &inl)->task);
            fixture_run(&fx, both, 2, base);
        }
        else
        {
            if( xtea )
            {
                /* A fresh service: both programs' providers start empty. */
                if( s > 0 )
                {
                    TaskWorker_ServiceFree(fx.service);
                    fx.service = TaskWorker_ServiceNewTest(&config);
                    fx.attached.io->workers = fx.service;
                    fx.detached.io->workers = fx.service;
                    TaskWorker_ServicePump(fx.service, 1, ++fx.now_ms);
                }
                printf("xtea phase: %s\n", k_xtea_phase_names[s]);
                xtea_prepare(keys_file, scenes[s], s);
            }
            base = heap_in_use();
            ToriRS_TaskQueue_Add(fx.attached.queue, &client_new(scenes[s], &fx.profile, &inl)->task);
            fixture_run(&fx, both, 1, base);
            if( xtea )
                xtea_prepare(keys_file, scenes[s], s);
            base = heap_in_use();
            ToriMem_CapResetPeak(ToriMem_WorkerCap());
            ToriRS_TaskQueue_Add(fx.detached.queue, &client_new(scenes[s], &fx.profile, &thr)->task);
            fixture_run(&fx, both + 1, 1, base);
            thr.cap_peak = ToriMem_CapPeak(ToriMem_WorkerCap());
            thr.cap_live = ToriMem_CapLive(ToriMem_WorkerCap());
            /* WRW_TREE=1: every group's live bytes now (both programs' runners
             * are alive: the game thread's serialized one and the thread's). */
            if( getenv("WRW_TREE") )
                ToriMem_DumpTree(stdout);
        }
        {
            /* WRW_PARTS=<prefix>: the thread's parts, concatenated, to
             * <prefix>_<x>_<z>.bin (what a scene hash reads). */
            char const* parts = getenv("WRW_PARTS");

            if( parts && parts[0] )
            {
                char path[1200];
                FILE* fp;

                snprintf(path, sizeof(path), "%s_%d_%d.bin", parts, scenes[s].zone_x, scenes[s].zone_z);
                fp = fopen(path, "wb");
                assert(fp);
                assert(fwrite(thr.parts, 1, thr.bytes, fp) == thr.bytes);
                fclose(fp);
            }
        }
        {
            int const same = inl.bytes == thr.bytes && memcmp(inl.parts, thr.parts, inl.bytes) == 0;

            printf(
                "scene %d,%d: elements=%d parts=%d bytes=%zu identical=%s | inline %.1f ms (build %.1f) heap+%.1f MB | "
                "%s %.1f ms (build %.1f) heap+%.1f MB\n",
                scenes[s].zone_x,
                scenes[s].zone_z,
                inl.elements,
                inl.part_count,
                inl.bytes,
                same ? "yes" : "NO",
                inl.t_ms,
                inl.build_ms,
                (double)inl.heap_peak / 1048576.0,
                thr.placement == TASKWORKER_IMPL_THREADED ? "thread" : "INLINE(no thread)",
                thr.t_ms,
                thr.build_ms,
                (double)thr.heap_peak / 1048576.0);
            {
                struct TaskWorker_WorldRebuildGathered counts;

                memset(&counts, 0, sizeof(counts));
                counts.squares = inl.squares;
                counts.locs = inl.locs;
                counts.models = inl.models;
                counts.placements = inl.placements;
                counts.model_faces = inl.model_faces;
                counts.placed_faces = inl.placed_faces;
                printf("  gathered squares=%d locs=%d models=%d placements=%d model_faces=%d placed_faces=%d | worker "
                       "cap peak %.1f MB, held after %.1f MB | admission figure %.1f MB\n",
                    inl.squares, inl.locs, inl.models, inl.placements, inl.model_faces, inl.placed_faces,
                    (double)thr.cap_peak / 1048576.0,
                    (double)thr.cap_live / 1048576.0,
                    (double)TaskWorker_WorldRebuild_PeakBytes(&counts) / 1048576.0);
                CHECK_PEAK(thr.cap_peak, TaskWorker_WorldRebuild_PeakBytes(&counts), scenes[s].zone_x, scenes[s].zone_z);
            }
            if( !same )
            {
                size_t at = 0;
                size_t const n = inl.bytes < thr.bytes ? inl.bytes : thr.bytes;
                char const* dump = getenv("WRW_DUMP");

                while( at < n && inl.parts[at] == thr.parts[at] )
                    at++;
                printf("  differ: inline %zu bytes, thread %zu, first at byte %zu\n", inl.bytes, thr.bytes, at);
                if( dump && dump[0] )
                {
                    char path[1200];
                    FILE* fp;

                    snprintf(path, sizeof(path), "%s_%d_%d_%d_inline.bin", dump, s, scenes[s].zone_x, scenes[s].zone_z);
                    fp = fopen(path, "wb");
                    fwrite(inl.parts, 1, inl.bytes, fp);
                    fclose(fp);
                    snprintf(path, sizeof(path), "%s_%d_%d_%d_thread.bin", dump, s, scenes[s].zone_x, scenes[s].zone_z);
                    fp = fopen(path, "wb");
                    fwrite(thr.parts, 1, thr.bytes, fp);
                    fclose(fp);
                }
                g_failures++;
            }
            /* WRW_DUMP_ALL=<prefix>: every scene's parts (inline), to compare two
             * runs -- one with the heap filled with a pattern (MallocPreScribble)
             * -- for bytes that were never written. */
            {
                char const* all = getenv("WRW_DUMP_ALL");

                if( all && all[0] )
                {
                    char path[1200];
                    FILE* fp;

                    snprintf(path, sizeof(path), "%s_%d_%d.bin", all, scenes[s].zone_x, scenes[s].zone_z);
                    fp = fopen(path, "wb");
                    assert(fp);
                    fwrite(inl.parts, 1, inl.bytes, fp);
                    fclose(fp);
                }
            }
            if( inl.placement != TASKWORKER_IMPL_TEST_SERIAL || thr.placement != TASKWORKER_IMPL_THREADED )
                g_failures++;
            check_read_scenes(&inl, &thr, scenes[s].zone_x, scenes[s].zone_z);
        }
        if( xtea )
        {
            int const same = inl.bytes == thr.bytes && memcmp(inl.parts, thr.parts, inl.bytes) == 0;

            printf("  xtea %s: rounds inline %d thread %d, missing at first %d/%d, failed %d/%d (scenery %d/%d), "
                   "threaded == serialized %s\n",
                k_xtea_phase_names[s], inl.rounds, thr.rounds, inl.missing_first, thr.missing_first, inl.failed,
                thr.failed, inl.failed_scenery, thr.failed_scenery, same ? "yes" : "NO");
            if( !same )
                g_failures++;
            if( s == XTEA_NOKEY && (inl.rounds != 1 || thr.rounds != 1 || thr.missing_first <= 0 || thr.failed_scenery) )
                g_failures++;
            if( s == XTEA_KEYED )
            {
                int const as_warmed = xtea_keyed.bytes == thr.bytes && memcmp(xtea_keyed.parts, thr.parts, thr.bytes) == 0;

                /* The same scene as the no-key phase's once it was warmed. */
                printf("  xtea: keyed == warmed after no key: %s\n", as_warmed ? "yes" : "NO");
                if( inl.rounds || thr.rounds || thr.failed_scenery || !as_warmed )
                    g_failures++;
            }
            if( s == XTEA_BADKEY )
            {
                printf("  xtea: keyed scene %zu bytes, with square %d,%d's scenery failed %zu\n", xtea_keyed.bytes,
                    XTEA_BAD_X, XTEA_BAD_Z, thr.bytes);
                if( thr.rounds || inl.failed_scenery != 1 || thr.failed_scenery != 1 || thr.bytes >= xtea_keyed.bytes )
                    g_failures++;
            }
            if( s == XTEA_NOKEY )
            {
                xtea_keyed = thr;
                thr.parts = NULL;
            }
        }
        run_free(&inl);
        run_free(&thr);
    }
    if( !xtea )
    {
        supersede_check(&fx, scenes[0], scenes[scene_count - 1], 1);
        supersede_check(&fx, scenes[0], scenes[scene_count - 1], 0);
    }
    {
        struct TaskWorker_Stats const* st = TaskWorker_ServiceStats(fx.service);

        printf("service: opens serial %d thread %d, restarts %d, lost %d\n", st->opens_serial, st->opens_thread,
            st->restarts, st->lost);
    }
    ToriRS_TaskQueue_Free(fx.attached.queue);
    ToriRS_IOBatch_Free(fx.attached.io);
    ToriRS_TaskQueue_Free(fx.detached.queue);
    ToriRS_IOBatch_Free(fx.detached.io);
    TaskWorker_ServiceFree(fx.service);
    free(xtea_keyed.parts);
    if( xtea )
    {
        snprintf(keys, sizeof(keys), "rm -rf '%s'", derived);
        if( system(keys) != 0 )
            abort();
        unsetenv("TORIRS_DERIVED_DIR");
    }
    if( g_worst_margin != INT64_MAX )
        printf("worst admission margin: %.1f MB (scene %d,%d)\n", (double)g_worst_margin / 1048576.0, g_worst_x,
            g_worst_z);
    printf("world_rebuild_worker_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
