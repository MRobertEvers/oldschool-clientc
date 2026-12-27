/*
 * A build whose models come late (WorldBuilder_BuildModelsLate) makes the scene
 * it makes when they were all there: byte for byte, as a scene part carries it.
 *
 * Each of world_rebuild_worker_test's twelve scenes is built with every model
 * resident, then again and again with the models hidden and brought only as the
 * build asks for them, in a scrambled order:
 *
 *   known      the facts of every model known beforehand, nothing asked for the
 *              region; models stay once they came
 *   unknown    no fact known: the region asks first; every model is taken away
 *              again after each step, so a read of one that was not asked for
 *              finds nothing
 *   scrambled  no fact known; zones asked for up to six ahead, some of their
 *              models brought early and some dropped again at random
 *   missing    as `unknown`, one model in forty never comes: the build ends,
 *              and every loc it knew keeps its place
 *
 * The first scene's bytes are written for wrmem_canon, whose hash must be the
 * committed one (tools/world_build_hash.py --late): the build this compares
 * with is the one the world rebuild ships.
 *
 *   late_models_test <directory holding cache.osrs242> <parts prefix|-> [zone_x,zone_z ...]
 *
 * MEMORY, one scene a process, its models really loaded from the cache:
 *
 *   late_models_test <directory> memory <all|keep|drop> zone_x,zone_z
 *
 * `all`: gathered whole, then built. `keep`: each zone's loaded when it is
 * asked for. `drop`: the same, and the source models dropped again after each
 * zone. Prints what was live, over the moment before the load began, at its
 * most and at the end.
 */
#include "coop/bridge/coop_bridge.h"
#include "asyncio.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/task_world_load.h"
#include "engine/world_builder/world_asset_source.h"
#include "engine/world_builder/world_builder.h"
#include "mem/torirs_mem.h"
#include "modelfacts/modelfacts.h"
#include "painters/painters.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"
#include "taskworker/taskworker_world_rebuild.h"
#include "toridraw.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "toridraw_wire.h"
#include "varp/varp_manager.h"
#include "world/world.h"
#include "world/world_wire.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MODEL_IDS (1 << 17)

static int g_failures;

static double
now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void
run_task(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_IOBatch* io,
    struct PlatformX_IO* px,
    struct ToriRS_Task* task)
{
    struct TaskRunner runner = { .queue = queue, .io = io, .px = px, .parallel = 1 };
    enum TaskRunnerStat stat;

    ToriRS_TaskQueue_Add(queue, task);
    do
        stat = TaskRunner_Step(&runner);
    while( stat != TASK_RUNNER_IDLE );
}

static uint32_t g_seed;

static uint32_t
rnd(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed >> 8;
}

/* ---- the source: the provider's records, its models behind a gate ------------ */

struct Gate
{
    struct WorldAssetSource provider;
    struct ToriRS_Texture texture; /* the client's answer in the worker's test */
    struct ModelFacts* facts;
    int open;        /* every model is here */
    int never_first; /* the next one asked for never comes either */
    uint8_t here[MODEL_IDS];
    uint8_t never[MODEL_IDS];
};

static struct Gate g_gate;

static struct ToriRS_Location*
gate_location(
    void* ud,
    int id)
{
    (void)ud;
    return WorldAssets_Location(&g_gate.provider, id);
}

static struct ToriRS_MapTerrain*
gate_terrain(
    void* ud,
    int id)
{
    (void)ud;
    return WorldAssets_MapTerrain(&g_gate.provider, id);
}

static struct ToriRS_MapLocs*
gate_scenery(
    void* ud,
    int id)
{
    (void)ud;
    return WorldAssets_MapScenery(&g_gate.provider, id);
}

static struct ToriRS_Flotype*
gate_flotype(
    void* ud,
    int id)
{
    (void)ud;
    return WorldAssets_Flotype(&g_gate.provider, id);
}

static struct ToriRS_Flotype*
gate_underlay(
    void* ud,
    int id)
{
    (void)ud;
    return WorldAssets_Underlay(&g_gate.provider, id);
}

static struct ToriRS_Texture*
gate_texture(
    void* ud,
    int id)
{
    (void)ud;
    (void)id;
    return &g_gate.texture;
}

static bool
gate_texture_is_sd(
    void* ud,
    int id)
{
    (void)ud;
    (void)id;
    return true;
}

static struct ToriRS_Model*
gate_model(
    void* ud,
    int id)
{
    (void)ud;
    assert(id >= 0);
    assert(id < MODEL_IDS);
    return g_gate.open || g_gate.here[id] ? WorldAssets_Model(&g_gate.provider, id) : NULL;
}

static struct ModelFacts**
gate_facts(void* ud)
{
    (void)ud;
    return &g_gate.facts;
}

static struct RSCache const*
gate_profile(void* ud)
{
    (void)ud;
    return WorldAssets_Profile(&g_gate.provider);
}

static struct WorldAssetSourceOps const k_gate = {
    .location = gate_location,
    .map_terrain = gate_terrain,
    .map_scenery = gate_scenery,
    .flotype = gate_flotype,
    .underlay = gate_underlay,
    .texture = gate_texture,
    .texture_is_sd = gate_texture_is_sd,
    .model = gate_model,
    .model_facts = gate_facts,
    .profile = gate_profile,
};

/* ---- the scene as one part (taskworker_world_rebuild.c wr_put_element) --------- */

struct Bytes
{
    uint8_t* at;
    size_t size;
};

/* A key names its world too: written as the order it is first met in. */
static int64_t g_keys[1 << 16];
static int64_t g_key_names[1 << 16];
static int64_t g_key_count;

static int
key_new(
    int64_t key,
    int64_t* name)
{
    size_t at = (size_t)(((uint64_t)key * 0x9e3779b97f4a7c15ull) >> 48);
    int fresh;

    while( g_keys[at] && g_keys[at] != key )
        at = (at + 1) & ((1u << 16) - 1u);
    fresh = g_keys[at] == 0;
    if( fresh )
    {
        g_keys[at] = key;
        g_key_names[at] = ++g_key_count;
    }
    *name = g_key_names[at];
    return fresh;
}

static void
put_scene(
    struct ToriDraw_WireOut* out,
    struct WorldBuilder* builder)
{
    struct ToriDraw_Scene* scene = builder->scene;
    int count = 0;

    memset(g_keys, 0, sizeof(g_keys));
    g_key_count = 0;
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
        count += ToriDraw_SceneElementPool(scene, id) == builder->static_pool;
    ToriDraw_WirePutI32(out, 1);
    ToriDraw_WirePutI32(out, count);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, id);
        struct ToriDraw_SceneElement rec;

        if( ToriDraw_SceneElementPool(scene, id) != builder->static_pool )
            continue;
        memcpy(&rec, el, sizeof(rec));
        memset(&rec.model, 0, sizeof(rec.model));
        rec.animation = NULL;
        rec.secondary_animation = NULL;
        rec.skeletal_animation = NULL;
        rec.posed_track = NULL;
        rec.posed_track2 = NULL;
        ToriDraw_WirePut(out, &rec, sizeof(rec));
        ToriDraw_WirePutI32(out, el->animation ? 1 : 0);
        if( el->model.kind == TORIDRAWMK_MODEL )
        {
            ToriDraw_WirePutI32(out, 1);
            ToriDraw_WireModelPut(out, el->model.u.model.model);
        }
        else if( el->model.kind == TORIDRAWMK_MODEL_SHARED )
        {
            int64_t name;
            int const first = key_new(el->model.u.shared->key, &name);

            ToriDraw_WirePutI32(out, first ? 3 : 2);
            ToriDraw_WirePutI64(out, name);
            if( first )
                ToriDraw_WireModelPut(out, &el->model.u.shared->base);
        }
        else if( el->model.kind == TORIDRAWMK_MODEL_LENT_FACES )
        {
            int64_t name;
            int const first = key_new(
                ToriDraw_ModelLentFacesKey(el->model.u.lent) ^ (int64_t)0x4c454e5400000000ll,
                &name);

            ToriDraw_WirePutI32(out, first ? 5 : 4);
            ToriDraw_WirePutI64(out, name);
            if( first )
                ToriDraw_WireSharedFacesPut(out, el->model.u.lent);
            ToriDraw_WireModelPutPrivate(out, &el->model.u.lent->base);
        }
        else
            ToriDraw_WirePutI32(out, 0);
    }
    ToriDraw_WirePutI32(out, 2);
    World_WireScenePut(out, builder->world);
    painter_wire_put(out, builder->paint->painter);
    WorldBuilder_WireHiddenPut(out, builder);
}

static struct Bytes
scene_bytes(struct WorldBuilder* builder)
{
    struct ToriDraw_WireOut out;
    struct Bytes b;

    ToriDraw_WireOutCount(&out);
    put_scene(&out, builder);
    b.size = out.at;
    b.at = malloc(b.size);
    assert(b.at);
    ToriDraw_WireOutInto(&out, b.at, b.size);
    put_scene(&out, builder);
    assert(out.at == b.size);
    return b;
}

/* ---- bringing models ------------------------------------------------------------ */

enum Mode
{
    MODE_ALL,
    MODE_KNOWN,
    MODE_UNKNOWN,
    MODE_SCRAMBLED,
    MODE_SCRAMBLED_2,
    MODE_MISSING,
    MODES,
};

static char const* const k_modes[MODES] = {
    "all resident", "known", "unknown", "scrambled", "scrambled", "missing",
};

struct Counts
{
    int region_wants;
    int rounds; /* zone rounds that asked for something */
    int models; /* models brought, again when they were taken away */
    int most;   /* the largest round */
    int missing;
};

static int
spent_always(void* ud)
{
    (void)ud;
    return 1;
}

/* `ids` in any order, each brought unless it never comes. */
static void
bring(
    int* ids,
    int count)
{
    for( int i = count - 1; i > 0; i-- )
    {
        int const k = (int)(rnd() % (uint32_t)(i + 1));
        int const t = ids[i];

        ids[i] = ids[k];
        ids[k] = t;
    }
    if( g_gate.never_first && count > 0 )
    {
        g_gate.never[ids[0]] = 1;
        g_gate.never_first = 0;
    }
    for( int i = 0; i < count; i++ )
        g_gate.here[ids[i]] = !g_gate.never[ids[i]];
}

static void
build_late(
    struct WorldBuilder* builder,
    enum Mode mode,
    struct Counts* counts)
{
    static int ids[MODEL_IDS];
    int done = 0;

    WorldBuilder_BuildModelsLate(builder);
    while( !done )
    {
        int n = WorldBuilder_RegionWants(builder, ids, MODEL_IDS);

        if( n > 0 )
        {
            counts->region_wants += n;
            bring(ids, n);
            if( WorldBuilder_RegionComplete(builder) )
                g_failures++;
        }
        if( mode == MODE_SCRAMBLED || mode == MODE_SCRAMBLED_2 )
        {
            int const far = 1 + (int)(rnd() % 6);

            /* Some of what later zones will want, first. */
            for( int ahead = far; ahead > 0; ahead-- )
            {
                n = WorldBuilder_NextZoneWants(builder, ahead, ids, MODEL_IDS);
                if( n > 1 )
                    bring(ids, (int)(rnd() % (uint32_t)n));
            }
        }
        n = WorldBuilder_NextZoneWants(builder, 0, ids, MODEL_IDS);
        if( n > 0 )
        {
            counts->rounds++;
            counts->models += n;
            counts->most = n > counts->most ? n : counts->most;
            bring(ids, n);
        }
        done = WorldBuilder_BuildStep(builder, spent_always, NULL);
        if( !done && builder->zones.models_missing > counts->missing )
            counts->missing = builder->zones.models_missing;
        if( mode == MODE_UNKNOWN || mode == MODE_MISSING )
            memset(g_gate.here, 0, sizeof(g_gate.here));
        else if( mode != MODE_KNOWN )
            for( int i = 0; i < MODEL_IDS; i++ )
                g_gate.here[i] = g_gate.here[i] && rnd() % 3 != 0;
    }
}

/* ---- the windows ----------------------------------------------------------------- */

struct Window
{
    enum WorldBuildKind kind;
    int zone_x;
    int zone_z;
    int chunks[32];
    int chunk_count;
    int32_t zones[WORLD_MAP_TERRAIN_LEVELS * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES];
};

static struct Window
window_centre(
    int zone_x,
    int zone_z)
{
    struct Window w = { .kind = WORLD_BUILD_CENTERZONE, .zone_x = zone_x, .zone_z = zone_z };

    for( int x = (zone_x - 6) / 8; x <= (zone_x + 6) / 8; x++ )
        for( int z = (zone_z - 6) / 8; z <= (zone_z + 6) / 8; z++ )
        {
            w.chunks[w.chunk_count * 2] = x;
            w.chunks[w.chunk_count * 2 + 1] = z;
            w.chunk_count++;
        }
    return w;
}

/* Lumbridge's zones in another arrangement: turned, lifted, some void
 * (world_builder_test_cache.c wb_test_instance_grid). */
static struct Window
window_instance(void)
{
    struct Window w = window_centre(404, 404);

    w.kind = WORLD_BUILD_INSTANCE;
    for( int level = 0; level < 2; level++ )
        for( int zx = 0; zx < WORLD_INSTANCE_ZONES; zx++ )
            for( int zz = 0; zz < WORLD_INSTANCE_ZONES; zz++ )
            {
                int const src_x = 50 * 8 + ((zx * 3 + level) % 8);
                int const src_z = 50 * 8 + ((zz * 5 + level) % 8);

                if( (zx * 7 + zz) % 11 == 0 || (level == 1 && zz > 8) )
                    continue;
                w.zones
                    [level * WORLD_INSTANCE_ZONES * WORLD_INSTANCE_ZONES +
                     zx * WORLD_INSTANCE_ZONES + zz] =
                    (((zx + zz * 2 + level) & 3) << 1) | ((src_z & 0x7ff) << 3) |
                    ((src_x & 0x3ff) << 14) | ((level == 1 && (zx & 1) ? 0 : level) << 24);
            }
    return w;
}

static struct Window
window_chunks(void)
{
    struct Window w = {
        .kind = WORLD_BUILD_CHUNKLIST, .zone_x = -1, .zone_z = -1, .chunk_count = 2
    };

    w.chunks[0] = 50;
    w.chunks[1] = 50;
    w.chunks[2] = 51;
    w.chunks[3] = 50;
    return w;
}

/* ---- one scene -------------------------------------------------------------------- */

static struct Bytes
build(
    enum Mode mode,
    struct Window const* window,
    struct Counts* counts,
    double* ms,
    int* scenery)
{
    struct WorldAssetSource const source = { &k_gate, &g_gate };
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    struct World* world = World_New();
    struct VarPManager varp;
    struct WorldBuilder* builder;
    struct Bytes bytes;
    double t;

    memset(counts, 0, sizeof(*counts));
    VarPManager_Init(&varp);
    builder = WorldBuilder_NewWithSource(world, &source, scene, &varp);
    WorldBuilder_SetSceneView(builder, TASKWORKER_WORLD_REBUILD_VIEW);
    builder->note_texture_wants = 0;
    ToriDraw_SceneSetDeferredPool(scene, builder->static_pool);
    g_gate.open = mode == MODE_ALL;
    memset(g_gate.here, 0, sizeof(g_gate.here));
    memset(g_gate.never, 0, sizeof(g_gate.never));
    g_gate.never_first = mode == MODE_MISSING;
    if( mode == MODE_MISSING )
        for( int i = 0; i < MODEL_IDS; i++ )
            g_gate.never[i] = rnd() % 40 == 0;
    if( mode != MODE_KNOWN && mode != MODE_MISSING )
    {
        ModelFacts_Free(g_gate.facts);
        g_gate.facts = NULL;
    }
    t = now_ms();
    if( window->kind == WORLD_BUILD_INSTANCE )
        WorldBuilder_BuildBeginInstance(
            builder, window->zone_x, window->zone_z, 104, window->zones);
    else if( window->kind == WORLD_BUILD_CHUNKLIST )
        WorldBuilder_BuildBeginChunklist(builder, window->chunks, window->chunk_count);
    else
        WorldBuilder_BuildBeginCenterzone(builder, window->zone_x, window->zone_z, 104);
    if( mode == MODE_ALL )
        (void)WorldBuilder_BuildStep(builder, NULL, NULL);
    else
        build_late(builder, mode, counts);
    *ms = now_ms() - t;
    *scenery = world->entities.scenery.active_count;
    bytes = scene_bytes(builder);
    ToriDraw_SceneSetDeferredPool(scene, -1);
    ToriDraw_SceneClearPool(scene, builder->static_pool);
    WorldBuilder_Free(builder);
    World_Free(world);
    ToriDraw_SceneFree(scene);
    World_ArenasReap();
    VarPManager_Free(&varp);
    return bytes;
}

static void
scene_check(
    struct Window const* window,
    char const* prefix)
{
    int const zone_x = window->zone_x;
    int const zone_z = window->zone_z;
    struct Bytes all = { 0 };
    int all_scenery = 0;

    for( int mode = 0; mode < MODES; mode++ )
    {
        struct Counts c;
        double ms;
        int scenery;
        struct Bytes b;
        int same;

        g_seed = (uint32_t)(zone_x * 7919 + zone_z * 31 + mode);
        /* `known` runs on the table the all-resident build filled, `missing`
         * on the last build's. */
        b = build((enum Mode)mode, window, &c, &ms, &scenery);
        if( mode == MODE_ALL )
        {
            all = b;
            all_scenery = scenery;
            printf(
                "%s %d,%d: %zu bytes, %d models known, %.1f ms\n",
                window->kind == WORLD_BUILD_INSTANCE    ? "instance"
                : window->kind == WORLD_BUILD_CHUNKLIST ? "chunks"
                                                        : "scene",
                zone_x,
                zone_z,
                b.size,
                g_gate.facts ? g_gate.facts->known_count : 0,
                ms);
            if( window->kind == WORLD_BUILD_CENTERZONE && strcmp(prefix, "-") != 0 )
            {
                char path[1200];
                FILE* fp;

                snprintf(path, sizeof(path), "%s_%d_%d.bin", prefix, zone_x, zone_z);
                fp = fopen(path, "wb");
                assert(fp);
                if( fwrite(b.at, 1, b.size, fp) != b.size )
                    abort();
                fclose(fp);
            }
            continue;
        }
        same = b.size == all.size && memcmp(b.at, all.at, b.size) == 0;
        printf(
            "  %-10s %s | region asked %4d, zones %3d rounds, %5d models, most %3d, missing %3d | "
            "%.1f ms\n",
            k_modes[mode],
            same ? "same" : "DIFFERS",
            c.region_wants,
            c.rounds,
            c.models,
            c.most,
            c.missing,
            ms);
        if( mode == MODE_MISSING )
        {
            /* Every loc has its place; some draw nothing. */
            if( scenery != all_scenery || (c.models > 0 && c.missing == 0) )
            {
                printf(
                    "  FAIL: %d scenery records of %d, %d missing\n",
                    scenery,
                    all_scenery,
                    c.missing);
                g_failures++;
            }
        }
        else if( !same || c.missing != 0 || (mode == MODE_KNOWN && c.region_wants != 0) )
        {
            printf("  FAIL\n");
            g_failures++;
        }
        free(b.at);
    }
    free(all.at);
}

/* ---- memory ------------------------------------------------------------------------ */

#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

static size_t
live_bytes(void)
{
#if defined(__APPLE__)
    malloc_statistics_t st;

    malloc_zone_statistics(NULL, &st);
    return st.size_in_use;
#else
    return 0;
#endif
}

static void
memory_run(
    char const* mode,
    int zone_x,
    int zone_z,
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_IOBatch* io,
    struct PlatformX_IO* px,
    struct CacheProvider* provider)
{
    static int ids[MODEL_IDS];
    struct Window const w = window_centre(zone_x, zone_z);
    struct WorldAssetSource const source = { &k_gate, &g_gate };
    struct TaskRunner runner = { .queue = queue, .io = io, .px = px, .parallel = 1 };
    int const all = strcmp(mode, "all") == 0;
    int const drop = strcmp(mode, "drop") == 0;
    struct ToriDraw_Scene* scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    struct World* world = World_New();
    struct VarPManager varp;
    struct WorldBuilder* builder;
    struct WorldLoadGatherOut out;
    size_t const base = live_bytes();
    size_t gathered;
    size_t most = 0;
    size_t end;
    int loaded = 0;
    int rounds = 0;
    int done = 0;

    memset(&out, 0, sizeof(out));
    out.textures_listed = 1;
    out.models_listed = !all;
    run_task(
        queue,
        io,
        px,
        CreateTask_WorldGatherFor(
            provider, queue, w.chunks, w.chunk_count, zone_x, zone_z, 104, NULL, NULL, &out));
    WorldLoadGatherOut_Reset(&out);
    gathered = live_bytes() - base;
    VarPManager_Init(&varp);
    builder = WorldBuilder_NewWithSource(world, &source, scene, &varp);
    WorldBuilder_SetSceneView(builder, TASKWORKER_WORLD_REBUILD_VIEW);
    ToriDraw_SceneSetDeferredPool(scene, builder->static_pool);
    g_gate.open = 1;
    WorldBuilder_BuildBeginCenterzone(builder, zone_x, zone_z, 104);
    if( !all )
        WorldBuilder_BuildModelsLate(builder);
    while( !done )
    {
        int n = all ? 0 : WorldBuilder_RegionWants(builder, ids, MODEL_IDS);
        size_t now;

        if( n == 0 && !all )
            n = WorldBuilder_NextZoneWants(builder, 0, ids, MODEL_IDS);
        for( int i = 0; i < n; i++ )
        {
            struct ToriRS_Task* task = CreateTask_ModelLoad(provider, ids[i]);

            if( task )
                ToriRS_TaskQueue_Add(queue, task);
        }
        if( n > 0 )
        {
            rounds++;
            loaded += n;
            while( TaskRunner_Step(&runner) != TASK_RUNNER_IDLE )
            {
            }
        }
        now = live_bytes() - base;
        most = now > most ? now : most;
        done = WorldBuilder_BuildStep(builder, spent_always, NULL);
        now = live_bytes() - base;
        most = now > most ? now : most;
        if( drop && !done )
            CacheProvider_DropBuildOnlyModels(provider);
    }
    CacheProvider_DropBuildOnlyModels(provider);
    end = live_bytes() - base;
    printf(
        "memory %s %d,%d: gathered %.1f MB, most %.1f MB, end %.1f MB, over the end %.1f MB | %d "
        "models in %d "
        "rounds | %d facts\n",
        mode,
        zone_x,
        zone_z,
        gathered / 1048576.0,
        most / 1048576.0,
        end / 1048576.0,
        (most - end) / 1048576.0,
        loaded,
        rounds,
        g_gate.facts ? g_gate.facts->known_count : 0);
}

int
main(
    int argc,
    char** argv)
{
    int scenes[24] = { 210, 391, 401, 428, 396, 432, 332, 412, 173, 362, 402, 400,
                       386, 431, 445, 320, 355, 379, 323, 410, 400, 450, 380, 330 };
    int scene_count = 12;
    char dir[1024];
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct ToriRS_IOBatch* io;
    struct ToriRS_TaskQueue* queue;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct Assets* assets;
    struct PlatformX_IO* px;

    if( argc < 3 )
    {
        fprintf(
            stderr,
            "usage: %s <directory holding cache.osrs242> <parts prefix|-> [zone_x,zone_z ...]\n",
            argv[0]);
        return 2;
    }
    if( argc > 3 && strcmp(argv[2], "memory") != 0 )
        for( scene_count = 0; scene_count + 3 < argc && scene_count < 12; scene_count++ )
            if( sscanf(
                    argv[scene_count + 3],
                    "%d,%d",
                    &scenes[scene_count * 2],
                    &scenes[scene_count * 2 + 1]) != 2 )
                return 2;
    ToriMem_Init();
    snprintf(dir, sizeof(dir), "%s/cache.osrs242", argv[1]);
    if( !RSCache_ProfileByName("osrs242", &profile) )
        abort();
    disk = RSCache_Dat2DiskNewFromDirectory(dir);
    if( !disk )
    {
        printf("late_models_test: no cache at %s\n", dir);
        return 2;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    io = ToriRS_IOBatch_New();
    queue = ToriRS_TaskQueue_New();
    bc = dat2_buildcache_new();
    provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct CoopBridge* const coop = CoopBridge_New(queue, queue, NULL);
    CacheProvider_SetCoop(provider, coop);
    assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    CacheProvider_SetProfile(provider, &profile);
    px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, disk);
    ToriDraw_Init();
    g_gate.provider = WorldAssets_FromProvider(provider);
    if( argc == 5 && strcmp(argv[2], "memory") == 0 )
    {
        int zone_x;
        int zone_z;

        if( sscanf(argv[4], "%d,%d", &zone_x, &zone_z) != 2 )
            return 2;
        memory_run(argv[3], zone_x, zone_z, queue, io, px, provider);
        return 0;
    }
    for( int s = 0; s < scene_count + (argc > 3 ? 0 : 2); s++ )
    {
        struct Window const w = s < scene_count    ? window_centre(scenes[s * 2], scenes[s * 2 + 1])
                                : s == scene_count ? window_instance()
                                                   : window_chunks();
        struct WorldLoadGatherOut out;

        memset(&out, 0, sizeof(out));
        out.textures_listed = 1;
        run_task(
            queue,
            io,
            px,
            CreateTask_WorldGatherFor(
                provider,
                queue,
                w.chunks,
                w.chunk_count,
                w.zone_x,
                w.zone_z,
                104,
                w.kind == WORLD_BUILD_INSTANCE ? w.zones : NULL,
                NULL,
                &out));
        WorldLoadGatherOut_Reset(&out);
        scene_check(&w, argv[2]);
    }
    printf("late_models_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
