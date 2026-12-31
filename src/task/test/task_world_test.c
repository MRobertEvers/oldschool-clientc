/*
 * The world rebuild's sealed tasks (task/kinds/task_world.h), read into a scene
 * as the game reads them: the same bytes wherever they were made.
 *
 *   task_world_test <directory holding cache.osrs242> [zone_x,zone_z ...]
 *       Twelve scenes, each with its region and zones made here, on the worker,
 *       and on the worker in a shuffled order. WRW_PARTS=<prefix>: the scenes'
 *       bytes, for tools/world_build_hash.py to hold to the committed hashes.
 *
 *   task_world_test <directory> events
 *       A newer window takes the place of one under way; the worker's store
 *       has nothing; the cache changes; the worker dies before the region,
 *       after it, and with zones half made; there is none.
 *
 *   task_world_test <directory> memory
 *       What the worker holds at its most, and one that may hold too little.
 *
 *   task_world_test <directory> xtea
 *       cache.osrs231, whose locs are encrypted: a worker whose store has no
 *       key, has the keys, and has a wrong one; and the same with no key at all.
 *       And cache.osrs184: what the client says to a worker of a square whose key
 *       it has stored, of one that reads without a key, and of one that nobody has
 *       the key of.
 *
 *   task_world_test <directory> nowhere
 *       Windows beside map squares that the cache does not have, one of them an
 *       instance's: the worker's, as any other.
 *
 *   task_world_test <directory> threads
 *       A region and its zones made here while the worker makes others: for
 *       ThreadSanitizer.
 *
 *   task_world_test <directory> skeletal [worker]
 *       A window whose locs play skeletal sequences: made without their matrices,
 *       which are asked for when a loc stands there, whatever came or went while
 *       its zone was on its way.
 *
 *   task_world_test <directory> time [worker]
 *       Four hundred rebuilds of two scenes, to run under a profiler.
 *
 *   make -C src test-task-world [TASK_TEST_ROOT=<directory>]
 */
#include "task/workers/task_workers.h"
#include "task/kinds/task_world.h"
#include "task/test/task_test.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_wire_parts.h"
#include "library/cache_library.h"
#include "mem/torimem_rscache.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_map_keys.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"
#include "task/task_runner.h"
#include "task/task_clock.h"
#include "toridraw.h"
#include "toridraw_animation.h"
#include "toridraw_scene.h"
#include "varp/varp_manager.h"
#include "world/world.h"
#include "xtea_config.h"

#include "engine/world_builder/test/scene_bytes.u.c"

#include <rscache.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#define ZONES_MAX 256
/* As the client has at once. */
#define AT_ONCE 36
#define MB (1024.0 * 1024.0)

static int g_lost;

struct Game
{
    struct RSCache profile;
    char dir[1024];
    struct RSCache_Dat2Disk* disk;
    struct PlatformX_IO* px;
    struct TaskRunner runner;
    struct Dat2BuildCache* build_cache;
    struct CacheProvider* provider;
    struct Assets* assets;
    struct ToriPlatform_WorkerThread* thread;
    struct TaskWorkers* task_workers;
    struct CacheLibrary* library;
    /* The library is told of no scene: every sequence is absent, as the
     * committed scenes were made. */
    struct ToriDraw_Scene* no_scene;
    int windows;
    /* Where a worker is told the store is; NULL: where it is. */
    char const* store;
    /* Its worker may be used. */
    int worker;
};

/* What a rebuild is to go through. */
struct Way
{
    char const* name;
    int worker;    /* it may have it */
    uint32_t seed; /* the zones in another order */
    /* The worker dies when so many zones have come, or: */
    int kill_at;
};

enum
{
    NOT_KILLED = -1,
    KILLED_AT_THE_REGION = -2,
    /* Not killed, and there may be no room on it. */
    WORKER_MAY_REFUSE = -3,
    /* Not killed, and its bytes are not wanted. */
    ONLY_TIMED = -4,
};

struct Rebuild
{
    struct Game* game;
    uint64_t window;
    struct SealedAnswer region_answer;
    struct ToriRS_Task* region_maker;
    struct TaskParcel* region;
    /* The live side, as the client has it. */
    struct ToriDraw_Scene* scene;
    struct VarPManager varps;
    struct World* world;
    struct WorldBuilder* live;
    int zone_x;
    int zone_z;
    struct WorldRegionReader reader;
    /* The places something is to be made for, in the order they are asked for. */
    int* places;
    int place_count;
    /* The zones being made; NULL: none is in that place. */
    struct ToriRS_Task* makers[AT_ONCE];
    struct SealedAnswer answers[AT_ONCE];
    int next;
    int landed;
    double region_ms;
    double whole_ms;
    int failed;
    /* Its locs that stood still for a sequence when their zone landed. */
    int late;
};

static double
now_ms(void)
{
    return (double)TaskClock_NowUs() / 1000.0;
}

static uint64_t
now_us(void* user)
{
    (void)user;
    return TaskClock_NowUs();
}

/* ---- the game --------------------------------------------------------------- */

static void
game_open(
    struct Game* game,
    char const* root,
    char const* cache,
    size_t worker_heap,
    int with_worker)
{
    char keys[1200];

    memset(game, 0, sizeof(*game));
    snprintf(game->dir, sizeof(game->dir), "%s/cache.%s", root, cache);
    if( !RSCache_ProfileByName(cache, &game->profile) )
        abort();
    game->disk = RSCache_Dat2DiskNewFromDirectory(game->dir);
    if( !game->disk )
    {
        printf("task_world_test: no cache at %s\n", game->dir);
        exit(2);
    }
    RSCache_Dat2DiskSetProfile(game->disk, &game->profile);
    snprintf(keys, sizeof(keys), "%s/xteas.json", game->dir);
    (void)RSCache_XteaConfigLoadKeys(keys);
    game->px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(game->px, game->disk);
    PlatformX_IO_InitCacheId(
        game->px,
        game->profile.epoch,
        game->profile.game,
        game->profile.revision,
        game->profile.quirks,
        game->dir);
    game->runner.queue = ToriRS_TaskQueue_New();
    game->runner.pass = ToriRS_Pass_New();
    game->runner.px = game->px;
    game->runner.role = TASK_RUNNER_ROLE_LATER;
    game->runner.parallel = 1;
    TaskRunner_SetClock(&game->runner, now_us, NULL);
    game->build_cache = dat2_buildcache_new();
    game->provider = dat2_buildcache_as_provider(game->build_cache);
    CacheProvider_SetAssetQueue(game->provider, game->runner.queue);
    game->assets = Assets_New(ToriRS_TaskQueue_Triggers(game->runner.queue));
    Dat2BuildCache_AttachAssets(game->build_cache, game->assets);
    AssetCache_RegisterLoaders(game->assets, game->provider);
    CacheProvider_SetProfile(game->provider, &game->profile);
    /* Every texture there, with no average colour, as the committed scenes
     * were made. */
    for( int id = 0; id < 1024; id++ )
    {
        struct ToriRS_Texture* const texture =
            ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*texture));

        assert(texture);
        CacheProvider_TextureAdd(game->provider, id, texture);
    }
    game->worker = with_worker;
    if( with_worker )
    {
        game->thread = ToriPlatform_WorkerThread_New();
        if( worker_heap )
            ToriPlatform_WorkerThread_SetHeapLimit(game->thread, worker_heap);
        ToriPlatform_WorkerThread_Start(game->thread);
    }
    game->task_workers = TaskWorkers_New(game->runner.queue, game->runner.queue, game->thread);
    CacheProvider_SetTaskWorkers(game->provider, game->task_workers);
    game->library = CacheLibrary_NewClient(game->provider, &game->no_scene, game->runner.queue);
    TaskWorkers_SetLibrary(game->task_workers, game->library);
    /* The worker's room is known from the first pump. */
    if( game->thread )
        TaskWorkers_Pump(game->task_workers, 1);
}

static void
game_close(struct Game* game)
{
    g_lost |= game->thread && ToriPlatform_WorkerThread_Lost(game->thread);
    ToriRS_TaskQueue_Free(game->runner.queue);
    ToriRS_Pass_Free(game->runner.pass);
    TaskWorkers_Free(game->task_workers);
    CacheLibrary_Free(game->library);
    ToriPlatform_WorkerThread_Free(game->thread);
    Assets_Free(game->assets);
    dat2_buildcache_free(game->build_cache);
    PlatformX_IO_Free(game->px);
    RSCache_Dat2DiskFree(game->disk);
}

/* A frame: what the worker sent, then the queue for a while. */
static void
frame(struct Game* game)
{
    struct timespec const nap = { 0, 50000 };

    if( game->thread )
        TaskWorkers_Pump(game->task_workers, game->worker);
    (void)TaskRunner_RunUntil(&game->runner, TaskClock_NowUs() + 4000u);
    nanosleep(&nap, NULL);
}

/* ---- a rebuild -------------------------------------------------------------- */

/* The window is an instance's, whose every zone is a copy of the one that would
 * stand there. */
static int g_instance;

static void
instance_of(struct CacheLibraryNeed* need)
{
    need->instance = 1;
    for( int level = 0; level < 4; level++ )
        for( int x = 0; x < 13; x++ )
            for( int z = 0; z < 13; z++ )
                need->templates[(level * 13 + x) * 13 + z] =
                    level << 24 | (need->zone_x - 6 + x) << 14 | (need->zone_z - 6 + z) << 3;
}

static struct TaskParcel*
window_parcel(
    struct Rebuild const* self,
    int zone_x,
    int zone_z)
{
    struct Game const* const game = self->game;
    struct WorldBuilder const* const live = self->live;
    struct TaskWorldWindow head = { .kind = WORLD_BUILD_CENTERZONE,
                                    .lowmem = live->lowmem,
                                    .lowmem_level = live->lowmem_level,
                                    .loc_occluders_off = live->loc_occluders_off,
                                    .ground_decor_blocks_inactive =
                                        live->ground_decor_blocks_inactive };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(head));
    struct TaskParcel* parcel;

    head.need = (struct CacheLibraryNeed){ .cache = { .profile = TaskCacheProfile_Of(
                                                          &game->profile) },
                                           .what = CACHE_LIBRARY_WINDOW,
                                           .zone_x = zone_x,
                                           .zone_z = zone_z,
                                           .scene_size = 104 };
    snprintf(
        head.need.cache.dir,
        sizeof(head.need.cache.dir),
        "%s",
        game->store ? game->store : game->dir);
    for( int x = (zone_x - 6) / 8; x <= (zone_x + 6) / 8; x++ )
        for( int z = (zone_z - 6) / 8; z <= (zone_z + 6) / 8; z++ )
        {
            head.need.squares[head.need.square_count * 2] = x;
            head.need.squares[head.need.square_count * 2 + 1] = z;
            head.need.square_count++;
        }
    if( g_instance )
    {
        head.kind = WORLD_BUILD_INSTANCE;
        instance_of(&head.need);
    }
    memcpy(head.readbit, self->varps.readbit, sizeof(head.readbit));
    head.varps = TaskLayout_Add(&layout, 0);
    head.varp_high = TaskLayout_Add(&layout, 0);
    head.varbits = TaskLayout_Add(&layout, 0);
    parcel = TaskParcel_New(&layout);
    TaskParcel_Write(parcel, at, &head, sizeof(head));
    return parcel;
}

static void
region_start(struct Rebuild* self)
{
    struct TaskWorldRegionIn const in = { self->window };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(in));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, at, &in, sizeof(in));
    self->region_maker = CreateTask_SealedBegun(self->game->task_workers, TASK_KIND_WORLD_REGION, 0, parcel, &self->region_answer);
    ToriRS_TaskQueue_Add(self->game->runner.queue, self->region_maker);
}

/* All but its beginning. */
static struct Rebuild*
rebuild_ready(
    struct Game* game,
    int zone_x,
    int zone_z)
{
    struct Rebuild* const self = calloc(1, sizeof(*self));

    assert(self);
    self->game = game;
    self->zone_x = zone_x;
    self->zone_z = zone_z;
    self->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    self->world = World_New();
    VarPManager_Init(&self->varps);
    self->live = WorldBuilder_New(self->world, game->provider, self->scene, &self->varps);
    self->window = TASK_KEY_SHELF | (uint64_t)++game->windows;
    TaskWorkers_Shelve(game->task_workers, self->window, window_parcel(self, zone_x, zone_z));
    return self;
}

static struct Rebuild*
rebuild_open(
    struct Game* game,
    int zone_x,
    int zone_z)
{
    struct Rebuild* const self = rebuild_ready(game, zone_x, zone_z);

    region_start(self);
    return self;
}

static void
rebuild_free(struct Rebuild* self)
{
    if( self->region_maker && !self->region_answer.ended )
        ToriRS_TaskQueue_Remove(self->game->runner.queue, self->region_maker);
    for( int i = 0; i < AT_ONCE; i++ )
        if( self->makers[i] && !self->answers[i].ended )
            ToriRS_TaskQueue_Remove(self->game->runner.queue, self->makers[i]);
    TaskWorkers_Unshelve(self->game->task_workers, self->window);
    free(self->places);
    WorldRegionReader_End(&self->reader);
    ToriDraw_SceneClearPool(self->scene, self->live->static_pool);
    WorldBuilder_Free(self->live);
    World_Free(self->world);
    ToriDraw_SceneFree(self->scene);
    VarPManager_Free(&self->varps);
    free(self);
}

/* The configs of its locs first, as the client. */
static void
region_locs(struct Rebuild* self)
{
    struct TaskWorldRegionOut const* const head =
        TASK_PARCEL_READ_ROOT(self->region, struct TaskWorldRegionOut);
    int32_t const* const locs = TASK_PARCEL_READ_AT(self->region, head->locs, int32_t);
    int pending = 0;

    for( int i = 0; i < head->loc_count; i++ )
        (void)Assets_Await(
            self->game->assets,
            AssetKey_Make(ASSET_KIND_CONFIG, locs[i], ASSET_CONFIG_LOC),
            &pending);
    while( pending > 0 )
        frame(self->game);
}

/* Read so many units at a time as a small frame has room for. */
#define UNITS_A_STEP 37

static void
region_read(struct Rebuild* self)
{
    struct TaskWorldRegionOut const* const head =
        TASK_PARCEL_READ_ROOT(self->region, struct TaskWorldRegionOut);
    struct World* const world = World_New();
    struct WorldBuilder* const staged =
        WorldBuilder_New(world, self->game->provider, self->scene, &self->varps);
    struct WorldRegionReader* const reader = &self->reader;
    ToriDraw_ZoneId* none;
    int places;

    self->failed = head->failed;
    WorldRegionReader_Begin(
        reader, TASK_PARCEL_READ_AT(self->region, head->bytes, void), (size_t)head->size);
    places = reader->side * reader->side;
    none = calloc((size_t)places, sizeof(*none));
    self->places = calloc((size_t)places, sizeof(*self->places));
    assert(none);
    assert(self->places);
    for( uint32_t at = 0; at < WorldRegionReader_Units(reader); at += UNITS_A_STEP )
        WorldRegionReader_Read(reader, staged, none, UNITS_A_STEP);
    WorldBuilder_RegionSwap(self->live, staged);
    for( int i = 0; i < places; i++ )
        if( reader->zone_first[i] < reader->zone_first[i + 1] )
            self->places[self->place_count++] = i;
    free(none);
    WorldBuilder_Free(staged);
    World_Free(world);
    TaskParcel_Free(self->region);
    self->region = NULL;
}

/* 1: its region is read. */
static int
region_step(struct Rebuild* self)
{
    if( !self->region_answer.ended )
        return 0;
    assert(self->region_answer.part);
    self->region = self->region_answer.part;
    region_locs(self);
    region_read(self);
    return 1;
}

static void
zone_start(
    struct Rebuild* self,
    int at,
    int zone)
{
    struct TaskWorldZoneIn const in = { .window = self->window, .zone = zone };
    struct TaskLayout layout = { 0 };
    TaskOffset const offset = TaskLayout_Add(&layout, sizeof(in));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, offset, &in, sizeof(in));
    self->answers[at] = (struct SealedAnswer){ 0 };
    self->makers[at] =
        CreateTask_SealedBegun(self->game->task_workers, TASK_KIND_WORLD_ZONE, 0, parcel, &self->answers[at]);
    ToriRS_TaskQueue_Add(self->game->runner.queue, self->makers[at]);
}

/* A KB at a time, and shown. */
static void
zone_read(
    struct Rebuild* self,
    void const* bytes,
    size_t size)
{
    int const late = self->live->late_count;
    struct WorldZoneReader reader;
    ToriDraw_ZoneId zone;

    WorldZoneReader_Begin(&reader, bytes, size);
    zone = self->reader.zones[reader.head.zone];
    for( size_t to = 1024; !WorldZoneReader_Read(&reader, self->live, &self->reader, to); )
        to += 1024;
    WorldZoneReader_End(&reader);
    ToriDraw_SceneZoneLanded(self->scene, zone, 0);
    ToriDraw_SceneZoneShow(self->scene, zone, TORIDRAW_ZONE_ID_NONE);
    self->late += self->live->late_count - late;
}

/* 1: every zone is in. */
static int
zones_step(struct Rebuild* self)
{
    for( int i = 0; i < AT_ONCE; i++ )
    {
        struct SealedAnswer* const answer = &self->answers[i];
        struct TaskParcel* part;
        struct TaskWorldZoneOut const* head;

        if( !self->makers[i] && self->next < self->place_count )
            zone_start(self, i, self->places[self->next++]);
        if( !self->makers[i] || !answer->ended )
            continue;
        part = answer->part;
        assert(part);
        head = TASK_PARCEL_READ_ROOT(part, struct TaskWorldZoneOut);
        zone_read(self, TASK_PARCEL_READ_AT(part, head->bytes, void), (size_t)head->size);
        TaskParcel_Free(part);
        self->makers[i] = NULL;
        self->landed++;
    }
    return self->landed == self->place_count;
}

static void
shuffle(
    struct Rebuild* self,
    uint32_t seed)
{
    for( int i = self->place_count - 1; i > 0; i-- )
    {
        int const place = self->places[i];
        int at;

        seed = seed * 1664525u + 1013904223u;
        at = (int)((seed >> 8) % (uint32_t)(i + 1));
        self->places[i] = self->places[at];
        self->places[at] = place;
    }
}

static struct Bytes
rebuild_bytes(struct Rebuild* self)
{
    return scene_bytes_of_region(self->live, &self->reader, self->zone_x, self->zone_z);
}

/* One rebuild from its window to its last zone; its scene's bytes. */
static struct Bytes
rebuild(
    struct Game* game,
    int zone_x,
    int zone_z,
    struct Way const* way)
{
    double const t0 = now_ms();
    struct TaskWorkersStats const before = TaskWorkers_Stats(game->task_workers);
    struct Rebuild* self;
    struct TaskWorkersStats after;
    struct Bytes bytes = { 0 };
    int killed = way->kill_at == NOT_KILLED || way->kill_at <= WORKER_MAY_REFUSE;

    game->worker = way->worker && game->thread;
    if( game->thread )
        TaskWorkers_Pump(game->task_workers, game->worker);
    self = rebuild_open(game, zone_x, zone_z);
    if( way->kill_at == KILLED_AT_THE_REGION )
    {
        /* It has the task, and has begun. */
        for( int i = 0; i < 20; i++ )
            frame(game);
        ToriPlatform_WorkerThread_Kill(game->thread);
        killed = 1;
    }
    while( !region_step(self) )
        frame(game);
    self->region_ms = now_ms() - t0;
    if( way->seed )
        shuffle(self, way->seed);
    while( !zones_step(self) )
    {
        if( !killed && self->landed >= way->kill_at )
        {
            ToriPlatform_WorkerThread_Kill(game->thread);
            killed = 1;
        }
        frame(game);
    }
    self->whole_ms = now_ms() - t0;
    after = TaskWorkers_Stats(game->task_workers);
    printf(
        "  %-22s region %6.1f ms, whole %6.1f ms | zones %3d | here %3d, worker %3d, again %3d, "
        "asked %d\n",
        way->name,
        self->region_ms,
        self->whole_ms,
        self->landed,
        after.here - before.here,
        after.worker - before.worker,
        after.run_again - before.run_again,
        after.asks - before.asks);
    CHECK(killed, "the worker was killed when it was meant to be");
    CHECK(
        !game->worker || way->kill_at != NOT_KILLED ||
            after.worker > before.worker,
        "the worker had its part");
    CHECK(game->worker || after.worker == before.worker, "with no worker to use, here");
    if( way->kill_at != ONLY_TIMED )
        bytes = rebuild_bytes(self);
    rebuild_free(self);
    return bytes;
}

static void
same(
    struct Bytes const* want,
    struct Bytes got,
    char const* what)
{
    size_t at = 0;

    if( want->size != got.size || memcmp(want->at, got.at, got.size) != 0 )
    {
        while( at < want->size && at < got.size && want->at[at] == got.at[at] )
            at++;
        printf(
            "  %s: %zu bytes, not %zu; the first other one at %zu\n",
            what,
            got.size,
            want->size,
            at);
        CHECK(0, "the scene is the same wherever it is made");
    }
    free(got.at);
}

static struct Way const k_here = { "here", 0, 0, NOT_KILLED };
static struct Way const k_worker = { "worker", 1, 0, NOT_KILLED };
static struct Way const k_worker_shuffled = { "worker, shuffled", 1, 77, NOT_KILLED };

/* ---- the runs --------------------------------------------------------------- */

static void
scenes_run(
    char const* root,
    int const (*scenes)[2],
    int count)
{
    char const* const prefix = getenv("WRW_PARTS");
    struct Game game;

    game_open(&game, root, "osrs242", 0, 1);
    for( int i = 0; i < count; i++ )
    {
        int const x = scenes[i][0];
        int const z = scenes[i][1];
        struct Bytes const here = rebuild(&game, x, z, &k_here);

        same(&here, rebuild(&game, x, z, &k_worker), "worker");
        same(&here, rebuild(&game, x, z, &k_worker_shuffled), "worker, shuffled");
        printf("scene %d,%d: %zu bytes\n", x, z, here.size);
        if( prefix && prefix[0] )
        {
            char path[1200];
            FILE* file;

            snprintf(path, sizeof(path), "%s_%d_%d.bin", prefix, x, z);
            file = fopen(path, "wb");
            assert(file);
            if( fwrite(here.at, 1, here.size, file) != here.size )
                abort();
            fclose(file);
        }
        free(here.at);
    }
    game_close(&game);
}

/* A newer window while the first is under way: at once, and with zones made. */
static void
supersede(
    char const* root,
    struct Bytes const* want)
{
    for( int late = 0; late < 2; late++ )
    {
        struct Game game;
        struct Rebuild* first;

        game_open(&game, root, "osrs242", 0, 1);
        first = rebuild_open(&game, 445, 320);
        if( late )
        {
            while( !region_step(first) )
                frame(&game);
            while( first->landed < 5 && !zones_step(first) )
                frame(&game);
        }
        else
            for( int i = 0; i < 20; i++ )
                frame(&game);
        rebuild_free(first);
        same(
            want,
            rebuild(
                &game,
                401,
                428,
                &(struct Way){
                    late ? "after a late one" : "after an early one", 1, 0, NOT_KILLED }),
            "a window after one let go");
        game_close(&game);
    }
}

/* What the worker holds at its most, with the largest scene known twice over;
 * then one that may have less and less. First of all, in a process of its own:
 * what a lost worker held is never given back. */
static void
memory_run(char const* root)
{
    static int const k_heaps[] = { 80, 56, 48, 24 };
    struct ToriMem_Cap* const cap = ToriMem_WorkerCap();
    struct Game game;
    struct Bytes want;

    game_open(&game, root, "osrs242", 0, 1);
    want = rebuild(&game, 210, 391, &k_worker);
    printf(
        "  its most %.1f MB, and %.1f after\n",
        (double)ToriMem_CapPeak(cap) / MB,
        (double)ToriMem_CapLive(cap) / MB);
    same(&want, rebuild(&game, 210, 391, &k_worker), "again");
    printf(
        "  its most %.1f MB, and %.1f after\n",
        (double)ToriMem_CapPeak(cap) / MB,
        (double)ToriMem_CapLive(cap) / MB);
    CHECK(ToriMem_CapPeak(cap) < (size_t)100 << 20, "the largest scene fits the worker");
    CHECK(!ToriPlatform_WorkerThread_Lost(game.thread), "the worker is there after it");
    free(want.at);
    game_close(&game);
    game_open(&game, root, "osrs242", 0, 0);
    want = rebuild(&game, 401, 428, &k_here);
    game_close(&game);
    for( size_t i = 0; i < sizeof(k_heaps) / sizeof(k_heaps[0]); i++ )
    {
        char name[32];

        snprintf(name, sizeof(name), "worker of %d MB", k_heaps[i]);
        game_open(&game, root, "osrs242", (size_t)k_heaps[i] << 20, 1);
        same(&want, rebuild(&game, 401, 428, &(struct Way){ name, 1, 0, WORKER_MAY_REFUSE }), name);
        CHECK(
            !ToriPlatform_WorkerThread_Lost(game.thread),
            "it is asked for no more than it has room for");
        game_close(&game);
    }
    free(want.at);
}

static void
events_run(char const* root)
{
    static struct Way const k_ways[] = {
        { "killed at the region", 1, 0, KILLED_AT_THE_REGION },
        { "killed after it",      1, 0, 0                    },
        { "killed at zone 30",    1, 0, 30                   },
    };
    struct Game game;
    struct Bytes want;

    game_open(&game, root, "osrs242", 0, 0);
    want = rebuild(&game, 401, 428, &k_here);
    /* No worker at all, and nobody says where. */
    same(
        &want,
        rebuild(&game, 401, 428, &(struct Way){ "no worker", 1, 5, NOT_KILLED }),
        "no worker");
    game_close(&game);
    supersede(root, &want);
    /* A store with nothing in it, that keeps nothing it is given: made here. The
     * window after it, whose store is right again, is the worker's; and so is
     * one after the cache was replaced under it. */
    game_open(&game, root, "osrs242", 0, 1);
    game.store = P_tmpdir;
    same(
        &want,
        rebuild(&game, 401, 428, &(struct Way){ "an empty store", 1, 0, NOT_KILLED }),
        "an empty store");
    CHECK(
        TaskWorkers_Stats(game.task_workers).run_again > 100 &&
            TaskWorkers_Stats(game.task_workers).lacked == TaskWorkers_Stats(game.task_workers).run_again &&
            TaskWorkers_Stats(game.task_workers).lacked_what != 0,
        "the worker lacked it all, and that is counted, with its kind");
    game.store = NULL;
    same(&want, rebuild(&game, 401, 428, &k_worker), "the store again");
    TaskWorkers_CacheChanged(game.task_workers);
    same(
        &want,
        rebuild(&game, 401, 428, &(struct Way){ "the cache changed", 1, 0, NOT_KILLED }),
        "the cache changed");
    game_close(&game);
    for( size_t i = 0; i < sizeof(k_ways) / sizeof(k_ways[0]); i++ )
    {
        game_open(&game, root, "osrs242", 0, 1);
        same(&want, rebuild(&game, 401, 428, &k_ways[i]), k_ways[i].name);
        CHECK(ToriPlatform_WorkerThread_Lost(game.thread), "the worker is lost");
        game_close(&game);
    }
    free(want.at);
}

/* The squares' keys as a store has them: none, all, and a wrong one. */
static void
keys_store(
    struct Game* game,
    char const* file,
    int phase)
{
    int32_t const wrong[4] = { 0x01020304, 0x05060708, 0x090a0b0c, 0x0d0e0f10 };

    for( int x = 48; x <= 52; x++ )
        for( int z = 48; z <= 52; z++ )
            if( phase == 0 )
                CHECK(
                    ToriPlatform_MapKeys_FileWrite(file, ToriPlatform_MapKeys_Square(x, z), NULL) ==
                        1,
                    "no key");
            else
                (void)PlatformX_IO_MapKeyPersist(game->px, x, z);
    if( phase == 2 )
        CHECK(
            ToriPlatform_MapKeys_FileWrite(file, ToriPlatform_MapKeys_Square(50, 50), wrong) == 1,
            "a wrong key");
}

/* A window whose squares are not all to be had: the worker's all the same. */
static void
made_there(
    char const* root,
    char const* cache,
    int zone_x,
    int zone_z)
{
    struct Game game;
    struct Bytes want;

    game_open(&game, root, cache, 0, 1);
    want = rebuild(&game, zone_x, zone_z, &k_here);
    same(&want, rebuild(&game, zone_x, zone_z, &k_worker), cache);
    CHECK(TaskWorkers_Stats(game.task_workers).run_again == 0, "nothing the worker lacked was with the client");
    free(want.at);
    game_close(&game);
}

static void
nowhere_run(char const* root)
{
    static int const k_beside[][2] = {
        { 60 * 8 + 4, 99 * 8 + 4 },
        { 400,        784        },
        /* None but the one it stands in. */
        { 23 * 8 + 4, 70 * 8 + 4 },
    };

    for( size_t i = 0; i < sizeof(k_beside) / sizeof(k_beside[0]); i++ )
        made_there(root, "osrs242", k_beside[i][0], k_beside[i][1]);
    g_instance = 1;
    made_there(root, "osrs242", k_beside[0][0], k_beside[0][1]);
    g_instance = 0;
}

/* ---- the client's library, asked by a worker's for squares' scenery ----------- */

/* Of rev 184, which has squares that are not encrypted. */
static struct CacheLibraryRecord const k_squares[] = {
    { ASSET_KIND_MAP_SCENERY, 50 << 16 | 50, 0 }, /* its key is in the key file */
    { ASSET_KIND_MAP_SCENERY, 41 << 16 | 81, 0 }, /* not encrypted, and has no key */
    { ASSET_KIND_MAP_SCENERY, 25 << 16 | 86, 0 }, /* encrypted, and nobody has its key */
};
#define SQUARE_COUNT ((int)(sizeof(k_squares) / sizeof(k_squares[0])))

static void
ask_for_squares(struct Game* game)
{
    struct CacheLibraryNeed need = { .what = CACHE_LIBRARY_RECORDS, .record_count = SQUARE_COUNT };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(need));
    struct TaskMsg msg = { .type = TASK_MSG_NEED, .owner = 1, .id = 1, .loop = 1 };

    need.records = TaskLayout_Add(&layout, sizeof(k_squares));
    msg.parcel = TaskParcel_New(&layout);
    TaskParcel_Write(msg.parcel, at, &need, sizeof(need));
    TaskParcel_Write(msg.parcel, need.records, k_squares, sizeof(k_squares));
    CacheLibrary_Take(game->library, msg, NULL);
}

static void
check_squares_answer(
    struct Game* game,
    char const* file)
{
    struct TaskMsg have;
    struct CacheLibraryHave const* head;
    struct CacheLibrarySaid const* said;
    void* records;
    int32_t key[4];

    while( !CacheLibrary_NextHave(game->library, &have, &records) )
        frame(game);
    CHECK(
        ToriPlatform_MapKeys_FileRead(file, ToriPlatform_MapKeys_Square(50, 50), key) == 1,
        "the key is stored when the worker is answered");
    head = TASK_PARCEL_READ_ROOT(have.parcel, struct CacheLibraryHave);
    said = TASK_PARCEL_READ_AT(have.parcel, head->said, struct CacheLibrarySaid);
    CHECK(head->said_count == 2, "nothing is said of the square whose key is stored");
    CHECK(
        head->said_count == 2 && said[0].record.id == k_squares[1].id &&
            said[0].word == CACHE_LIBRARY_NO_KEY,
        "a square that is here and has no key");
    CHECK(
        head->said_count == 2 && said[1].record.id == k_squares[2].id &&
            said[1].word == CACHE_LIBRARY_NOWHERE,
        "a square that nobody can read");
    TaskParcel_Free(have.parcel);
}

/* The tasks' turns alone, until all of them wait for the executor. */
static void
run_tasks_without_executor(struct Game* game)
{
    struct ToriRS_TaskQueue* const queue = game->runner.queue;
    int turns = 1;

    while( turns > 0 )
    {
        struct ToriRS_Task* next;

        turns = 0;
        for( struct ToriRS_Task* task = queue->head; task; task = next )
        {
            next = task->next;
            if( task->parked )
                continue;
            (void)ToriRS_TaskQueue_RunTask(queue, game->runner.pass, task);
            turns++;
        }
    }
}

static void
stored_keys_run(char const* root)
{
    int const square = ToriPlatform_MapKeys_Square(50, 50);
    struct Game game;
    char file[1400];
    int32_t key[4];

    game_open(&game, root, "osrs184", 0, 0);
    if( !ToriPlatform_MapKeys_FilePath(game.dir, file, sizeof(file)) )
        abort();
    CHECK(ToriPlatform_MapKeys_FileRead(file, square, key) == 0, "no key is stored yet");
    ask_for_squares(&game);
    check_squares_answer(&game, file);

    /* Again, with the squares loaded. */
    CHECK(ToriPlatform_MapKeys_FileWrite(file, square, NULL) == 1, "not stored any more");
    ask_for_squares(&game);
    run_tasks_without_executor(&game);
    CHECK(
        ToriPlatform_MapKeys_FileRead(file, square, key) == 0,
        "a task writes no file: it asks the executor to");
    PlatformX_IO_Process(game.px, game.runner.pass->door);
    ToriRS_IO_Sent(game.runner.pass->door);
    check_squares_answer(&game, file);
    game_close(&game);
}

static void
xtea_run(char const* root)
{
    static char const* const k_phases[] = { "no key stored",
                                            "the keys stored",
                                            "a wrong key stored" };
    char derived[1100];
    char command[2400];
    char file[1400];
    struct Bytes want = { 0 };

    snprintf(derived, sizeof(derived), "%s/task_world_xtea_%d", P_tmpdir, (int)getpid());
    snprintf(command, sizeof(command), "rm -rf '%s' && mkdir -p '%s'", derived, derived);
    if( system(command) != 0 )
        abort();
    setenv("TORIRS_DERIVED_DIR", derived, 1);
    for( int phase = 0; phase < 3; phase++ )
    {
        struct Game game;

        game_open(&game, root, "osrs231", 0, 1);
        assert(RSCache_MapLocsEncrypted(&game.profile));
        if( !ToriPlatform_MapKeys_FilePath(game.dir, file, sizeof(file)) )
            abort();
        if( phase == 0 )
            want = rebuild(&game, 402, 400, &k_here);
        keys_store(&game, file, phase);
        same(
            &want,
            rebuild(&game, 402, 400, &(struct Way){ k_phases[phase], 1, 0, NOT_KILLED }),
            k_phases[phase]);
        CHECK(
            TaskWorkers_Stats(game.task_workers).run_again == 0,
            "a key it has not, or has wrong, the worker is given");
        game_close(&game);
    }
    free(want.at);
    /* The same cache with no key file: its squares' locs are nobody's. */
    snprintf(
        command,
        sizeof(command),
        "mkdir -p '%s/cache.osrs231' && ln -s \"$(cd '%s' && pwd)\"/cache.osrs231/main_file_cache.* '%s/cache.osrs231/'",
        derived,
        root,
        derived);
    if( system(command) != 0 )
        abort();
    snprintf(file, sizeof(file), "%s/none", derived);
    setenv("TORIRS_DERIVED_DIR", file, 1);
    made_there(derived, "osrs231", 402, 400);
    stored_keys_run(root);
    snprintf(command, sizeof(command), "rm -rf '%s'", derived);
    CHECK(system(command) == 0, "its own directory goes");
}

static void
threads_run(char const* root)
{
    struct Game alone;
    struct Game game;
    struct Rebuild* here;
    struct Rebuild* worker;
    struct Bytes first;
    int here_in = 0;
    int worker_in = 0;
    int done = 0;

    game_open(&game, root, "osrs242", 0, 1);
    game_open(&alone, root, "osrs242", 0, 0);
    here = rebuild_open(&alone, 401, 428);
    worker = rebuild_open(&game, 401, 428);
    while( !done )
    {
        frame(&alone);
        frame(&game);
        here_in = here_in || region_step(here);
        worker_in = worker_in || region_step(worker);
        done = here_in && zones_step(here);
        done = worker_in && zones_step(worker) && done;
    }
    first = rebuild_bytes(here);
    same(&first, rebuild_bytes(worker), "at the same time");
    free(first.at);
    rebuild_free(here);
    rebuild_free(worker);
    game_close(&alone);
    game_close(&game);
}

/* What the locs of map square 60,99 of rev 242 play: 23 of them. */
static int const k_skeletal[] = { 13385, 13884, 13893, 13376, 13398, 13395 };
#define SKELETAL_COUNT ((int)(sizeof(k_skeletal) / sizeof(k_skeletal[0])))

static void
run_task(
    struct Rebuild* self,
    struct ToriRS_Task* task)
{
    assert(task);
    ToriRS_TaskQueue_Add(self->game->runner.queue, task);
    while( self->game->runner.queue->head )
        frame(self->game);
}

/* How many of them the live scene's locs still want. */
static int
skeletal_missing(struct Rebuild* self)
{
    static int missing[4096];
    int const n = WorldBuilder_LocSequencesMissing(self->live, missing, 4096);
    int count = 0;

    for( int i = 0; i < n; i++ )
        for( int k = 0; k < SKELETAL_COUNT; k++ )
            count += missing[i] == k_skeletal[k];
    return count;
}

static int
skeletal_bind(struct Rebuild* self)
{
    int bound = 0;

    for( int k = 0; k < SKELETAL_COUNT; k++ )
        bound += WorldBuilder_BindLocSequence(self->live, k_skeletal[k], 0);
    return bound;
}

static void
skeletal_load(
    struct Rebuild* self,
    int matrices)
{
    for( int k = 0; k < SKELETAL_COUNT; k++ )
        if( !matrices )
            run_task(self, CreateTask_SequenceLoad(self->game->provider, self->scene, k_skeletal[k]));
        else
            run_task(self, CreateTask_SkeletalLoad(self->game->provider, self->scene, k_skeletal[k]));
}

static void
skeletal_zones(struct Rebuild* self)
{
    while( !zones_step(self) )
        frame(self->game);
}

static void
skeletal_run(
    char const* root,
    int worker)
{
    struct Game game;
    struct Rebuild* self;
    int late;

    game_open(&game, root, "osrs242", 0, worker);

    /* The records are here, and no matrices: what makes the zones does without. */
    self = rebuild_ready(&game, 60 * 8 + 4, 99 * 8 + 4);
    game.no_scene = self->scene;
    skeletal_load(self, 0);
    region_start(self);
    while( !region_step(self) )
        frame(&game);
    skeletal_zones(self);
    late = self->late;
    CHECK(late >= 23, "its locs stand still");
    CHECK(skeletal_missing(self) == SKELETAL_COUNT, "and want all of them");
    for( int k = 0; k < SKELETAL_COUNT; k++ )
        CHECK(
            !ToriDraw_SceneAnimationGet(self->scene, k_skeletal[k])->skeletal,
            "making a zone brings no matrices");
    CHECK(skeletal_bind(self) == 0, "nothing is bound without them");
    skeletal_load(self, 1);
    CHECK(skeletal_missing(self) == SKELETAL_COUNT, "a loc wants what has come and is not bound");
    CHECK(skeletal_bind(self) >= 23, "bound when they are here");
    CHECK(skeletal_missing(self) == 0, "and wanted no more");
    rebuild_free(self);

    /* The matrices are here when the window is made, and let go before its zones
     * land: nothing plays them yet. */
    self = rebuild_ready(&game, 60 * 8 + 4, 99 * 8 + 4);
    game.no_scene = self->scene;
    skeletal_load(self, 0);
    skeletal_load(self, 1);
    region_start(self);
    while( !region_step(self) )
        frame(&game);
    CHECK(skeletal_missing(self) == 0, "nothing is wanted when the region is there");
    for( int i = 0; i <= TORIDRAW_SKELETAL_KEEP_TICKS; i++ )
        ToriDraw_SceneSkeletalTick(self->scene, 0);
    CHECK(ToriDraw_SceneSkeletalBytes(self->scene) == 0, "they are let go");
    skeletal_zones(self);
    CHECK(self->late == late, "its locs stand still, and are counted");
    CHECK(skeletal_missing(self) == SKELETAL_COUNT, "they are wanted again");
    skeletal_load(self, 1);
    CHECK(skeletal_bind(self) >= 23, "and bound");
    rebuild_free(self);

    /* Here all along: bound as the zones land, and held by the locs. */
    self = rebuild_ready(&game, 60 * 8 + 4, 99 * 8 + 4);
    game.no_scene = self->scene;
    skeletal_load(self, 0);
    skeletal_load(self, 1);
    region_start(self);
    while( !region_step(self) )
        frame(&game);
    skeletal_zones(self);
    CHECK(skeletal_missing(self) == 0, "nothing is wanted");
    for( int i = 0; i <= 2 * TORIDRAW_SKELETAL_KEEP_TICKS; i++ )
        ToriDraw_SceneSkeletalTick(self->scene, 0);
    for( int k = 0; k < SKELETAL_COUNT; k++ )
        CHECK(
            ToriDraw_SceneAnimationGet(self->scene, k_skeletal[k])->skeletal != NULL,
            "what a loc plays is not let go");
    rebuild_free(self);
    game.no_scene = NULL;
    game_close(&game);
}

/* What a rebuild costs this thread, its records resident: made here, or on the
 * worker and only read here. */
static void
time_run(
    char const* root,
    int worker)
{
    struct Way const way = { worker ? "worker" : "here", worker, 0, ONLY_TIMED };
    struct Game game;

    game_open(&game, root, "osrs242", 0, 1);
    for( int i = 0; i < 400; i++ )
        (void)rebuild(&game, i & 1 ? 401 : 396, i & 1 ? 428 : 432, &way);
    game_close(&game);
}

int
main(
    int argc,
    char** argv)
{
    int scenes[24][2] = {
        { 210, 391 },
        { 401, 428 },
        { 396, 432 },
        { 332, 412 },
        { 173, 362 },
        { 402, 400 },
        { 386, 431 },
        { 445, 320 },
        { 355, 379 },
        { 323, 410 },
        { 400, 450 },
        { 380, 330 }
    };
    int count = 12;

    if( argc < 2 )
    {
        fprintf(
            stderr,
            "usage: %s <directory holding cache.osrs242> "
            "[events|memory|xtea|nowhere|threads|skeletal|time|zone_x,zone_z ...]\n",
            argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    /* As the client: what a library allocates is counted by the worker's cap. */
    ToriMem_InstallRSCache();
    ToriMem_InstallToriDraw();
    ToriMem_InstallHMap();
    ToriMem_InstallBZip();
    ToriDraw_Init();
    if( argc > 2 && strcmp(argv[2], "events") == 0 )
        events_run(argv[1]);
    else if( argc > 2 && strcmp(argv[2], "memory") == 0 )
        memory_run(argv[1]);
    else if( argc > 2 && strcmp(argv[2], "xtea") == 0 )
        xtea_run(argv[1]);
    else if( argc > 2 && strcmp(argv[2], "nowhere") == 0 )
        nowhere_run(argv[1]);
    else if( argc > 2 && strcmp(argv[2], "threads") == 0 )
        threads_run(argv[1]);
    else if( argc > 2 && strcmp(argv[2], "skeletal") == 0 )
        skeletal_run(argv[1], argc > 3 && strcmp(argv[3], "worker") == 0);
    else if( argc > 2 && strcmp(argv[2], "time") == 0 )
        time_run(argv[1], argc > 3 && strcmp(argv[3], "worker") == 0);
    else
    {
        if( argc > 2 )
            for( count = 0; count + 2 < argc && count < 24; count++ )
                if( sscanf(argv[count + 2], "%d,%d", &scenes[count][0], &scenes[count][1]) != 2 )
                    return 2;
        scenes_run(argv[1], scenes, count);
    }
    ToriMem_PagePoolRelease();
    /* The tables the libraries make once: a lost worker's memory is lost. */
    if( !g_lost && ToriMem_LiveTotal() > (intptr_t)2 << 20 )
    {
        ToriMem_DumpTree(stdout);
        CHECK(0, "something was not freed");
    }
    printf("task_world_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
