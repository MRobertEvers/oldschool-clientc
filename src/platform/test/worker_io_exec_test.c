/*
 * THE WORKER PROGRAM'S LOAD EXECUTOR (platform/platform_worker_io.h,
 * platform_worker_io_exec.c) under the game thread's own loading path.
 *
 * Real load tasks -- a map square's terrain and scenery, the loc config group
 * (a loc), a model, two reference tables -- awaited through an Assets table
 * on a provider instance of their own, over the worker executor, and compared
 * with what the game thread's path (TaskRunner + PlatformX_IO on the same
 * cache) lands for the same keys:
 *
 *   full    the persisted store is the whole cache: every key LANDED, and what
 *           landed is what the game thread's path landed (a digest per key);
 *   holes   a store holding only some records (written with rscache's file
 *           store into a sparse directory, as a JS5 lane's disk is): the keys
 *           whose records are missing end NOT_RESIDENT, the rest land as on
 *           the game thread;
 *   nomaps  the same without the maps reference table: both map keys end
 *           NOT_RESIDENT, passed up through the map loads (piece 3).
 *
 * Natively the store is read by platform_x_worker_io.c. As wasm (node,
 * NODERAWFS) the same C answers through platform_web_worker_io.c/.js and
 * their IndexedDB pool, the store being a page reader (Module.torirsStoreRead)
 * this test supplies, and the game thread's digests are the native run's
 * (`--emit <file>` natively, `--expect <file>` in wasm).
 *
 * `--two-runners`: two threads at once, each with its own trigger state (its
 * queue's), Assets table, provider and executor, running the full store's
 * keys many times -- the ThreadSanitizer run (test-worker-io-exec-tsan, built
 * with WORKER_IO_EXEC_NO_GAME_THREAD: its reference is one runner alone).
 *
 * The worker side's queue is pumped here by hand (pump_worker): running a task
 * queue inside a worker program is the machinery's (taskworker.h), not yet in
 * code.
 */
#include "asyncio.h"
#include "coop/bridge/coop_bridge.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/torirs_map_from_rscache.h"
#include "engine/torirs_types.h"
#include "mem/torirs_mem.h"
#include "platform/platform_map_keys.h"
#include "platform/platform_worker_io.h"
#include "task_runner.h"

#include <rscache.h>

#include "dat2disk.h"
#include "reference_table.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(__EMSCRIPTEN__)
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <emscripten.h>
#endif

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

/* ---- the keys ------------------------------------------------------------ */

#define MAP_X 50
#define MAP_Z 50
#define LOC_ID 1276

enum
{
    K_TERRAIN = 0,
    K_SCENERY,
    K_LOC,
    K_MODEL,
    K_REF_MAPS,
    K_REF_MODELS,
    K_COUNT
};

static char const* const k_key_names[K_COUNT] = {
    "map_terrain", "map_scenery", "loc_config", "model", "ref_table_maps", "ref_table_models",
};

static void
keys_make(
    struct AssetKey keys[K_COUNT],
    int model_id)
{
    keys[K_TERRAIN] = AssetKey_Make(ASSET_KIND_MAP_TERRAIN, CacheProvider_MapId(MAP_X, MAP_Z), 0);
    keys[K_SCENERY] = AssetKey_Make(ASSET_KIND_MAP_SCENERY, CacheProvider_MapId(MAP_X, MAP_Z), 0);
    keys[K_LOC] = AssetKey_Make(ASSET_KIND_CONFIG, LOC_ID, ASSET_CONFIG_LOC);
    keys[K_MODEL] = AssetKey_Make(ASSET_KIND_MODEL, model_id, 0);
    keys[K_REF_MAPS] = AssetKey_Make(ASSET_KIND_REF_TABLE, RSCACHE_DAT2_TABLE_MAPS, 0);
    keys[K_REF_MODELS] = AssetKey_Make(ASSET_KIND_REF_TABLE, RSCACHE_DAT2_TABLE_MODELS, 0);
}

static char const*
outcome_name(int outcome)
{
    if( outcome == ASSET_OUTCOME_LANDED )
        return "LANDED";
    if( outcome == ASSET_OUTCOME_FAILED )
        return "FAILED";
    if( outcome == ASSET_OUTCOME_DROPPED )
        return "DROPPED";
    if( outcome == ASSET_OUTCOME_NOT_RESIDENT )
        return "NOT_RESIDENT";
    return "?";
}

/* ---- what landed, as a digest -------------------------------------------- */

static uint64_t
fnv(
    uint64_t h,
    void const* data,
    size_t size)
{
    unsigned char const* p = data;

    for( size_t i = 0; i < size; i++ )
    {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

#define FNV_INT(h, v)                                                                              \
    do                                                                                             \
    {                                                                                              \
        int64_t const fnv_v_ = (int64_t)(v);                                                       \
        (h) = fnv((h), &fnv_v_, sizeof(fnv_v_));                                                   \
    } while( 0 )

static uint64_t
digest_ref_table(struct RSCache_ReferenceTable const* table)
{
    uint64_t h = 0xcbf29ce484222325ull;

    assert(table);
    FNV_INT(h, table->archive_count);
    for( int i = 0; i < table->archive_count; i++ )
    {
        int const has = RSCache_ReferenceTableHasArchive(table, i);

        FNV_INT(h, has);
        if( !has )
            continue;
        FNV_INT(h, RSCache_ReferenceTableCrc(table, i));
        FNV_INT(h, RSCache_ReferenceTableVersion(table, i));
        FNV_INT(h, RSCache_ReferenceTableChildCount(table, i));
    }
    return h;
}

static uint64_t
digest(
    struct CacheProvider* provider,
    struct Dat2BuildCache* bc,
    int k,
    struct AssetKey key)
{
    uint64_t h = 0xcbf29ce484222325ull;

    if( k == K_TERRAIN )
    {
        struct ToriRS_MapTerrain* t = CacheProvider_MapTerrainGet(provider, key.id);
        int const n = TORIRS_MAP_TERRAIN_X * TORIRS_MAP_TERRAIN_Z * TORIRS_MAP_TERRAIN_LEVELS;

        if( !t )
            return 0;
        /* Every tile as the builder reads it: stored fields and the height
         * each column resolves to. */
        for( int i = 0; i < n; i++ )
        {
            struct ToriRS_MapFloor column[TORIRS_MAP_TERRAIN_LEVELS];
            int const x = i % TORIRS_MAP_TERRAIN_X;
            int const z = (i / TORIRS_MAP_TERRAIN_X) % TORIRS_MAP_TERRAIN_Z;
            int const level = i / (TORIRS_MAP_TERRAIN_X * TORIRS_MAP_TERRAIN_Z);
            struct ToriRS_MapFloor const* f = &column[level];

            ToriRS_MapTerrainColumn(t, x, z, column);

            FNV_INT(h, f->overlay_id);
            FNV_INT(h, f->underlay_id);
            FNV_INT(h, f->height);
            FNV_INT(h, f->settings);
            FNV_INT(h, f->shape);
            FNV_INT(h, f->rotation);
            FNV_INT(h, f->has_authored_height);
            FNV_INT(h, f->authored_height);
        }
        return h;
    }
    if( k == K_SCENERY )
    {
        struct ToriRS_MapLocs* m = CacheProvider_MapSceneryGet(provider, key.id);

        if( !m )
            return 0;
        FNV_INT(h, m->locs_count);
        for( int i = 0; i < m->locs_count; i++ )
        {
            FNV_INT(h, m->locs[i].loc_id);
            FNV_INT(h, m->locs[i].shape_select);
            FNV_INT(h, m->locs[i].orientation);
            FNV_INT(h, m->locs[i].chunk_pos_x);
            FNV_INT(h, m->locs[i].chunk_pos_z);
            FNV_INT(h, m->locs[i].chunk_pos_level);
        }
        return h;
    }
    if( k == K_LOC )
    {
        struct ToriRS_Location* loc = CacheProvider_LocationGet(provider, key.id);

        if( !loc )
            return 0;
        h = fnv(h, loc->name, strlen(loc->name));
        FNV_INT(h, loc->size_x);
        FNV_INT(h, loc->shapes_and_model_count);
        for( int i = 0; i < loc->shapes_and_model_count; i++ )
        {
            FNV_INT(h, loc->lengths ? loc->lengths[i] : -1);
            for( int j = 0; loc->models && loc->lengths && j < loc->lengths[i]; j++ )
                FNV_INT(h, loc->models[i][j]);
        }
        return h;
    }
    if( k == K_MODEL )
    {
        struct ToriRS_Model* m = CacheProvider_ModelGet(provider, key.id);

        if( !m )
            return 0;
        FNV_INT(h, m->vertex_count);
        FNV_INT(h, m->face_count);
        h = fnv(h, m->vertices_x, (size_t)m->vertex_count * sizeof(*m->vertices_x));
        h = fnv(h, m->vertices_y, (size_t)m->vertex_count * sizeof(*m->vertices_y));
        h = fnv(h, m->vertices_z, (size_t)m->vertex_count * sizeof(*m->vertices_z));
        h = fnv(h, m->face_indices_a, (size_t)m->face_count * sizeof(*m->face_indices_a));
        h = fnv(h, m->face_indices_b, (size_t)m->face_count * sizeof(*m->face_indices_b));
        h = fnv(h, m->face_indices_c, (size_t)m->face_count * sizeof(*m->face_indices_c));
        if( m->face_colors )
            h = fnv(h, m->face_colors, (size_t)m->face_count * sizeof(*m->face_colors));
        return h;
    }
    assert(k == K_REF_MAPS || k == K_REF_MODELS);
    {
        struct RSCache_ReferenceTable const* table = dat2_buildcache_reference_table_get(bc, key.id);

        /* Not landed (nomaps): 0, as the other kinds digest an absent record. */
        if( !table )
            return 0;
        return digest_ref_table(table);
    }
}

/* ---- the driver: awaits every key through the table ---------------------- */

struct Driver
{
    struct ToriRS_Task task;
    struct pt pt;
    struct Assets* assets;
    struct AssetKey keys[K_COUNT];
    enum AssetOutcome outcome[K_COUNT];
    int join;
};

static int
driver_run(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Driver* d = (struct Driver*)base;

    (void)io;
    PT_BEGIN(&d->pt);
    for( int i = 0; i < K_COUNT; i++ )
        (void)Assets_AwaitOutcome(d->assets, d->keys[i], &d->join, &d->outcome[i]);
    TASK_AWAIT_ASSETS(&d->task, &d->pt, d->join);
    PT_END(&d->pt);
}

static void
driver_free(struct ToriRS_Task* base)
{
    /* The driver is the caller's storage. */
    (void)base;
}

static struct ToriRS_TaskVTable k_driver_vtable = {
    .run = driver_run,
    .free = driver_free,
};

static void
driver_init(
    struct Driver* d,
    struct Assets* assets,
    struct AssetKey const keys[K_COUNT])
{
    memset(d, 0, sizeof(*d));
    d->task.vtable = &k_driver_vtable;
    snprintf(d->task.name, sizeof(d->task.name), "ExecTestDriver");
    d->assets = assets;
    memcpy(d->keys, keys, sizeof(d->keys));
    PT_INIT(&d->pt);
}

/* ---- a side: a provider instance, its table, its queue ------------------- */

struct Side
{
    struct ToriRS_TaskQueue* queue;
    struct CoopBridge* coop;
    struct ToriRS_IOBatch* io;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct Assets* assets;
    struct Driver driver;
};

static void
side_init(
    struct Side* s,
    struct RSCache const* profile)
{
    memset(s, 0, sizeof(*s));
    s->queue = ToriRS_TaskQueue_New();
    s->io = ToriRS_IOBatch_New();
    s->bc = dat2_buildcache_new();
    s->provider = dat2_buildcache_as_provider(s->bc);
    CacheProvider_SetAssetQueue(s->provider, s->queue);
    s->coop = CoopBridge_New(s->queue, s->queue, NULL);
    CacheProvider_SetCoop(s->provider, s->coop);
    CacheProvider_SetComputeQueue(s->provider, s->queue);
    CacheProvider_SetProfile(s->provider, profile);
    /* One runner: the table's awaiters park in the queue's trigger state. */
    s->assets = Assets_New(ToriRS_TaskQueue_Triggers(s->queue));
    Dat2BuildCache_AttachAssets(s->bc, s->assets);
    AssetCache_RegisterLoaders(s->assets, s->provider);
}

static void
side_free(struct Side* s)
{
    assert(s->queue->head == NULL);
    Assets_Close(s->assets);
    ToriRS_TaskQueue_Free(s->queue);
    CoopBridge_Free(s->coop);
    ToriRS_IOBatch_Free(s->io);
    Assets_Free(s->assets);
    dat2_buildcache_free(s->bc);
}

/*
 * One pass of the worker side's queue by hand: every task that is neither
 * parked nor waiting on a read runs once, then the pass's reads go to the
 * executor. 1: work remains; 0: the queue is empty; -1: stuck (nothing ready,
 * nothing in flight, the queue not empty).
 */
static int
pump_worker(
    struct Side* s,
    struct ToriPlatform_WorkerIOExec* exec)
{
    int ran = 0;
    struct ToriRS_Task* next;

    for( struct ToriRS_Task* t = s->queue->head; t; t = next )
    {
        next = t->next;
        if( t->parked || t->io.pending )
            continue;
        (void)ToriRS_TaskQueue_RunTask(s->queue, s->io, t);
        ran++;
    }
    ToriPlatform_WorkerIOExec_Process(exec, s->io);
    ToriRS_IOBatch_Reset(s->io);
    if( !s->queue->head )
        return 0;
    if( !ran && ToriPlatform_WorkerIOExec_InFlight(exec) == 0 )
    {
        int ready = 0;

        for( struct ToriRS_Task* t = s->queue->head; t; t = t->next )
            ready |= !t->parked && !t->io.pending;
        if( !ready )
            return -1;
    }
    return 1;
}

/* ---- results ------------------------------------------------------------- */

struct Result
{
    int outcome[K_COUNT];
    uint64_t digest[K_COUNT];
};

static void
side_result(
    struct Side* s,
    struct Result* r)
{
    for( int k = 0; k < K_COUNT; k++ )
    {
        r->outcome[k] = s->driver.outcome[k];
        r->digest[k] = digest(s->provider, s->bc, k, s->driver.keys[k]);
    }
}

/* A store variant: which keys' records it lacks. The E_ ones are the
 * ENCRYPTED square of an older cache (cache.osrs231, below 237): its loc
 * archive opens only with the square's key, read from the persisted key store
 * (platform/platform_map_keys.h). E_KEYED: the store holds the right key;
 * E_NOKEY: none (NOT_RESIDENT, the client persists it and asks again);
 * E_BADKEY: a wrong one (FAILED through BAD_KEY -- never "no locs", never
 * NOT_RESIDENT, which would be asked again forever). */
enum Variant
{
    V_FULL = 0,
    V_HOLES,
    V_NOMAPS,
    E_KEYED,
    E_NOKEY,
    E_BADKEY,
    V_COUNT
};

#define V_PLAIN_COUNT E_KEYED
#define ENC_CACHE "osrs231"

static char const* const k_variant_names[V_COUNT] = { "full", "holes", "nomaps", "enc_keyed", "enc_nokey",
                                                     "enc_badkey" };

static int
expect_not_resident(
    int variant,
    int k)
{
    /* The square's archive (terrain and scenery share one in a nameless maps
     * table) and the model are not stored; without the maps reference table
     * neither is that. */
    if( variant == V_HOLES )
        return k == K_TERRAIN || k == K_SCENERY || k == K_MODEL;
    if( variant == V_NOMAPS )
        return k == K_TERRAIN || k == K_SCENERY || k == K_MODEL || k == K_REF_MAPS;
    /* Only the loc archive is keyed: terrain (mX_Z) is plain. */
    if( variant == E_NOKEY )
        return k == K_SCENERY;
    return 0;
}

static int
expect_failed(
    int variant,
    int k)
{
    return variant == E_BADKEY && k == K_SCENERY;
}

/* The worker's result against the game thread's: a key the store lacks ends
 * NOT_RESIDENT and lands nothing; every other key lands what the game
 * thread's path landed. */
static void
compare(
    char const* where,
    int variant,
    struct Result const* game,
    struct Result const* worker)
{
    for( int k = 0; k < K_COUNT; k++ )
    {
        CHECK(game->outcome[k] == ASSET_OUTCOME_LANDED, "%s: the game thread's %s: %s", where, k_key_names[k],
            outcome_name(game->outcome[k]));
        if( expect_failed(variant, k) )
        {
            CHECK(worker->outcome[k] == ASSET_OUTCOME_FAILED, "%s %s: %s: %s, not FAILED", where,
                k_variant_names[variant], k_key_names[k], outcome_name(worker->outcome[k]));
            CHECK(worker->digest[k] == 0, "%s %s: %s: landed with a wrong key", where, k_variant_names[variant],
                k_key_names[k]);
        }
        else if( expect_not_resident(variant, k) )
        {
            CHECK(worker->outcome[k] == ASSET_OUTCOME_NOT_RESIDENT, "%s %s: %s: %s, not NOT_RESIDENT", where,
                k_variant_names[variant], k_key_names[k], outcome_name(worker->outcome[k]));
            CHECK(worker->digest[k] == 0, "%s %s: %s: landed though not resident", where, k_variant_names[variant],
                k_key_names[k]);
        }
        else
        {
            CHECK(worker->outcome[k] == ASSET_OUTCOME_LANDED, "%s %s: %s: %s, not LANDED", where,
                k_variant_names[variant], k_key_names[k], outcome_name(worker->outcome[k]));
            CHECK(worker->digest[k] == game->digest[k] && worker->digest[k] != 0,
                "%s %s: %s: digest %016llx, game thread %016llx", where, k_variant_names[variant], k_key_names[k],
                (unsigned long long)worker->digest[k], (unsigned long long)game->digest[k]);
        }
    }
}

static void
print_result(
    char const* label,
    struct Result const* r)
{
    printf("  %-14s", label);
    for( int k = 0; k < K_COUNT; k++ )
        printf(" %s=%s/%04llx", k_key_names[k], outcome_name(r->outcome[k]),
            (unsigned long long)(r->digest[k] & 0xffff));
    printf("\n");
}

/* ---- the store's records (rscache's file store on the full cache) -------- */

static struct RSCache_Dat2Disk* g_full_disk;

static int g_model_table;
static int g_maps_table;
static int g_configs_table;
static int g_loc_group;
static int g_terrain_archive;
static int g_scenery_archive;
static int g_model_id;
/* The variant being run: which records its store lacks (lacks()). */
static int g_variant;
/* The encrypted square's key (cache.osrs231's xteas.json), and the wrong one
 * the E_BADKEY store holds. */
static int32_t g_enc_key[4];
static int32_t g_enc_bad_key[4];

/* Open `<root>/cache.<name>` as the cache under test: its tables, the
 * square's archives, a model, the keys. */
static int model_for_test(void);
static int
name_archive(
    struct RSCache_ReferenceTable const* table,
    char const* fmt,
    int x,
    int z);
static void
cache_open(
    char const* root,
    char const* name,
    struct RSCache* profile,
    struct AssetKey keys[K_COUNT])
{
    char path[1100];
    struct RSCache_RecordAddress addr;
    struct RSCache_ReferenceTable* maps;

    snprintf(path, sizeof(path), "%s/cache.%s", root, name);
    g_full_disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !g_full_disk )
    {
        printf("FAIL %s: not present\n", path);
        exit(1);
    }
    if( !RSCache_ProfileByName(name, profile) )
        abort();
    RSCache_Dat2DiskSetProfile(g_full_disk, profile);
    g_maps_table = RSCache_Dat2DiskTableForGame(profile->game, RSCACHE_DAT2_TABLE_MAPS);
    g_model_table = RSCache_Dat2DiskTableForGame(profile->game, RSCACHE_DAT2_TABLE_MODELS);
    g_configs_table = RSCache_Dat2DiskTableForGame(profile->game, RSCACHE_DAT2_TABLE_CONFIGS);
    addr = RSCache_RecordAddressFor(profile, RSCACHE_TYPE_LOC);
    assert(addr.group_shift == 0);
    g_loc_group = addr.group;
    maps = RSCache_Dat2DiskReferenceTable(g_full_disk, g_maps_table);
    assert(maps);
    g_terrain_archive = name_archive(maps, "m%d_%d", MAP_X, MAP_Z);
    g_scenery_archive = name_archive(maps, "l%d_%d", MAP_X, MAP_Z);
    assert(g_terrain_archive >= 0);
    assert(g_scenery_archive >= 0);
    g_model_id = model_for_test();
    keys_make(keys, g_model_id);
    if( RSCache_MapLocsEncrypted(profile) )
    {
        struct RSCache_XteaTable* table;
        char keys_path[1200];

        snprintf(keys_path, sizeof(keys_path), "%s/xteas.json", path);
        table = RSCache_XteaTableLoad(keys_path);
        assert(table);
        if( !RSCache_XteaTableSquareKey(table, MAP_X, MAP_Z, g_enc_key) )
            abort();
        RSCache_XteaTableFree(table);
        for( int i = 0; i < 4; i++ )
            g_enc_bad_key[i] = g_enc_key[i] ^ 0x5a5a5a5a;
    }
}

static int
name_archive(
    struct RSCache_ReferenceTable const* table,
    char const* fmt,
    int x,
    int z)
{
    char name[16];
    int hash;

    snprintf(name, sizeof(name), fmt, x, z);
    hash = RSCache_ArchiveNameHashDat2(name);
    for( int i = 0; i < table->archive_count; i++ )
        if( RSCache_ReferenceTableIdentifier((struct RSCache_ReferenceTable*)table, i) == hash )
            return i;
    /* A nameless maps table: the square's region id, terrain and locs in one
     * archive (as the map loads resolve it). */
    hash = RSCache_MapSquareId(x, z);
    if( hash >= 0 && hash < table->archive_count && RSCache_ReferenceTableHasArchive(table, hash) )
        return hash;
    return -1;
}

/* Does the variant's store lack record (table, archive)? */
static int
lacks(
    int table,
    int archive)
{
    /* The encrypted variants differ only in the persisted key: every record
     * is stored. */
    if( g_variant == V_FULL || g_variant >= E_KEYED )
        return 0;
    if( table == g_maps_table && (archive == g_terrain_archive || archive == g_scenery_archive) )
        return 1;
    if( table == g_model_table && archive == g_model_id )
        return 1;
    if( g_variant == V_NOMAPS && table == RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID && archive == g_maps_table )
        return 1;
    return 0;
}

#if defined(__EMSCRIPTEN__)

/* ---- wasm: the store is a page reader the pool calls --------------------- */

/* Module.torirsStoreRead's C half: the raw container, or NULL (not stored). */
EMSCRIPTEN_KEEPALIVE uint8_t*
wtest_store_get(
    int table,
    int archive,
    int* size)
{
    struct RSCache_Dat2Store store = RSCache_Dat2DiskFileStore(g_full_disk);
    uint8_t* data = NULL;

    *size = 0;
    /* The persisted key store's record of a square (platform_map_keys.h): the
     * variant's. */
    if( table == TORIPLATFORM_MAP_KEYS_TABLE )
    {
        if( (g_variant != E_KEYED && g_variant != E_BADKEY) ||
            archive != ToriPlatform_MapKeys_Square(MAP_X, MAP_Z) )
            return NULL;
        data = RSCACHE_MALLOC(TORIPLATFORM_MAP_KEY_BYTES);
        assert(data);
        ToriPlatform_MapKeys_Encode(g_variant == E_KEYED ? g_enc_key : g_enc_bad_key, data);
        *size = TORIPLATFORM_MAP_KEY_BYTES;
        return data;
    }
    if( lacks(table, archive) )
        return NULL;
    if( store.get(store.user, table, archive, &data, size) != 1 )
        return NULL;
    return data;
}

EMSCRIPTEN_KEEPALIVE void
wtest_store_free(uint8_t* data)
{
    RSCACHE_FREE(data);
}

#endif

/* ---- natively: the game thread's path, and a sparse store ---------------- */

#if !defined(__EMSCRIPTEN__)

#if !defined(WORKER_IO_EXEC_NO_GAME_THREAD)
/* The game thread's path over `px` (the caller's: its disk and identity set). */
static void
run_game_thread_px(
    struct PlatformX_IO* px,
    struct RSCache const* profile,
    struct AssetKey const keys[K_COUNT],
    struct Result* out)
{
    struct Side s;
    struct TaskRunner runner;

    side_init(&s, profile);
    memset(&runner, 0, sizeof(runner));
    runner.queue = s.queue;
    runner.io = s.io;
    runner.px = px;
    runner.parallel = 1;
    driver_init(&s.driver, s.assets, keys);
    ToriRS_TaskQueue_Add(s.queue, &s.driver.task);
    while( TaskRunner_Step(&runner) != TASK_RUNNER_IDLE )
    {
    }
    side_result(&s, out);
    side_free(&s);
}

static void
run_game_thread(
    struct RSCache const* profile,
    struct AssetKey const keys[K_COUNT],
    struct Result* out)
{
    struct PlatformX_IO* px = PlatformX_IO_New();

    PlatformX_IO_InitDat2Disk(px, g_full_disk);
    run_game_thread_px(px, profile, keys, out);
    PlatformX_IO_Free(px);
}
#endif

/* Copy one record of the full cache into `sparse` (rscache's file store). */
static void
copy_record(
    struct RSCache_Dat2Disk* sparse,
    int table,
    int archive)
{
    struct RSCache_Dat2Store from = RSCache_Dat2DiskFileStore(g_full_disk);
    struct RSCache_Dat2Store to = RSCache_Dat2DiskFileStore(sparse);
    uint8_t* data = NULL;
    int size = 0;
    int rc;

    rc = from.get(from.user, table, archive, &data, &size);
    assert(rc == 1);
    rc = to.put(to.user, table, archive, data, size);
    assert(rc == 0);
    if( table == RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID && to.commit_table )
        (void)to.commit_table(to.user, archive);
    RSCACHE_FREE(data);
}

/* A sparse store in `dir` holding the records the keys need, minus what the
 * variant lacks (lacks(): a JS5 lane's disk that has not fetched them). */
static void
make_sparse(char const* dir)
{
    struct RSCache_Dat2Disk* sparse;
    char cmd[1200];
    int const want[][2] = {
        { RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, g_configs_table },
        { RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, g_model_table },
        { RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, g_maps_table },
        { g_configs_table, g_loc_group },
        { g_maps_table, g_terrain_archive },
        { g_maps_table, g_scenery_archive },
        { g_model_table, g_model_id },
    };

    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", dir, dir);
    if( system(cmd) != 0 )
        abort();
    sparse = RSCache_Dat2DiskNewSparseFromDirectory(dir);
    assert(sparse);
    for( size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++ )
        if( !lacks(want[i][0], want[i][1]) && !(i == 5 && g_scenery_archive == g_terrain_archive) )
            copy_record(sparse, want[i][0], want[i][1]);
    RSCache_Dat2DiskFree(sparse);
}

static void
worker_run(
    char const* dir,
    struct RSCache const* profile,
    struct AssetKey const keys[K_COUNT],
    struct Result* out,
    struct ToriPlatform_WorkerIOExecStats* stats)
{
    struct Side s;
    struct ToriPlatform_WorkerIOExec* exec = ToriPlatform_WorkerIOExec_New(dir, profile);
    int r;
    int passes = 0;

    side_init(&s, profile);
    driver_init(&s.driver, s.assets, keys);
    ToriRS_TaskQueue_Add(s.queue, &s.driver.task);
    while( (r = pump_worker(&s, exec)) > 0 )
        passes++;
    CHECK(r == 0, "the worker side's queue is stuck after %d passes", passes);
    side_result(&s, out);
    if( stats )
        *stats = ToriPlatform_WorkerIOExec_Stats(exec);
    side_free(&s);
    ToriPlatform_WorkerIOExec_Free(exec);
}

#if !defined(WORKER_IO_EXEC_NO_GAME_THREAD)
/* ---- the encrypted square of an older cache ------------------------------ */

static int
key_file_holds(
    char const* path,
    int32_t const want[4])
{
    int32_t key[4];

    if( !ToriPlatform_MapKeys_FileRead(path, ToriPlatform_MapKeys_Square(MAP_X, MAP_Z), key) )
        return 0;
    return memcmp(key, want, sizeof(key)) == 0 ? 1 : -1;
}

static void
worker_variant(
    int variant,
    char const* cache_dir,
    struct RSCache const* profile,
    struct AssetKey const keys[K_COUNT],
    struct Result const* game)
{
    struct Result w;
    struct ToriPlatform_WorkerIOExecStats st;

    g_variant = variant;
    worker_run(cache_dir, profile, keys, &w, &st);
    print_result(k_variant_names[variant], &w);
    printf("  %-14s exec: %u reads, %u landed, %u not resident, %u failed\n", "", st.reads, st.landed,
        st.not_resident, st.failed);
    compare("native", variant, game, &w);
    if( variant == E_BADKEY )
        CHECK(st.not_resident == 0 && st.failed >= 1, "enc_badkey: the wrong key read as %u not resident, %u failed",
            st.not_resident, st.failed);
}

/*
 * cache.osrs231 (map locs encrypted), square MAP_X,MAP_Z. The game thread's
 * store has the lane's LOADED key (xteas.json); the persisted store -- what a
 * worker reads -- is a scratch TORIRS_DERIVED_DIR, so nothing is written
 * beside the shared cache.
 */
static void
encrypted_phase(
    char const* root,
    struct Result* game)
{
    struct RSCache profile;
    struct AssetKey keys[K_COUNT];
    struct PlatformX_IO* px;
    struct Result r;
    char derived[1100];
    char cache_dir[1100];
    char nokeys_dir[1300];
    char keys_file[1400];
    char cmd[1300];

    snprintf(derived, sizeof(derived), "%s/worker_io_exec_keys_%d", P_tmpdir, (int)getpid());
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", derived, derived);
    if( system(cmd) != 0 )
        abort();
    setenv("TORIRS_DERIVED_DIR", derived, 1);
    cache_open(root, ENC_CACHE, &profile, keys);
    assert(RSCache_MapLocsEncrypted(&profile));
    snprintf(cache_dir, sizeof(cache_dir), "%s/cache.%s", root, ENC_CACHE);
    if( !ToriPlatform_MapKeys_FilePath(cache_dir, keys_file, sizeof(keys_file)) )
        abort();
    printf("TEST: the encrypted square, cache.%s: square %d,%d (m %d, l %d), key %08x..., persisted at %s\n",
        ENC_CACHE, MAP_X, MAP_Z, g_terrain_archive, g_scenery_archive, (unsigned)g_enc_key[0], keys_file);

    /* The game thread, the lane's key file loaded. */
    px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, g_full_disk);
    PlatformX_IO_InitCacheId(px, profile.epoch, profile.game, profile.revision, profile.quirks, cache_dir);
    run_game_thread_px(px, &profile, keys, game);
    print_result("game thread", game);
    CHECK(key_file_holds(keys_file, g_enc_key) == 0, "a loaded key was persisted before anyone asked");

    /* No key persisted: NOT_RESIDENT for the locs, terrain plain. Then the
     * client's warm step, and the same ask lands. */
    worker_variant(E_NOKEY, cache_dir, &profile, keys, game);
    CHECK(PlatformX_IO_MapKeyPersist(px, MAP_X, MAP_Z) == 1, "the game thread had no key to persist");
    CHECK(key_file_holds(keys_file, g_enc_key) == 1, "the warm step did not persist the key");
    worker_variant(E_KEYED, cache_dir, &profile, keys, game);

    /* A wrong key in the persisted store: FAILED (BAD_KEY), not "no locs". */
    CHECK(ToriPlatform_MapKeys_FileWrite(keys_file, ToriPlatform_MapKeys_Square(MAP_X, MAP_Z), g_enc_bad_key) == 1,
        "could not write the wrong key");
    worker_variant(E_BADKEY, cache_dir, &profile, keys, game);
    PlatformX_IO_Free(px);

    /* The game thread with no key file of its own: a server's stale key
     * fails the load and is refused (store and persisted copy); the next one
     * sent is used and persisted. */
    snprintf(nokeys_dir, sizeof(nokeys_dir), "%s/nokeys/cache.%s", derived, ENC_CACHE);
    px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, g_full_disk);
    PlatformX_IO_InitCacheId(px, profile.epoch, profile.game, profile.revision, profile.quirks, nokeys_dir);
    CHECK(ToriPlatform_MapKeys_FileWrite(keys_file, ToriPlatform_MapKeys_Square(MAP_X, MAP_Z), NULL) == 1,
        "could not clear the persisted key");
    CHECK(PlatformX_IO_MapKeyPut(px, MAP_X, MAP_Z, g_enc_bad_key) == 1, "a sent key was not taken");
    CHECK(key_file_holds(keys_file, g_enc_bad_key) == 1, "a sent key was not persisted");
    run_game_thread_px(px, &profile, keys, &r);
    print_result("game, stale", &r);
    CHECK(r.outcome[K_SCENERY] == ASSET_OUTCOME_FAILED && r.digest[K_SCENERY] == 0,
        "the game thread's load with a stale key: %s", outcome_name(r.outcome[K_SCENERY]));
    CHECK(key_file_holds(keys_file, g_enc_bad_key) == 0, "the refused key is still persisted");
    CHECK(PlatformX_IO_MapKeyPut(px, MAP_X, MAP_Z, g_enc_key) == 1, "the next sent key was not taken");
    run_game_thread_px(px, &profile, keys, &r);
    print_result("game, resent", &r);
    CHECK(r.outcome[K_SCENERY] == ASSET_OUTCOME_LANDED && r.digest[K_SCENERY] == game->digest[K_SCENERY],
        "the game thread's load with the resent key: %s", outcome_name(r.outcome[K_SCENERY]));
    CHECK(key_file_holds(keys_file, g_enc_key) == 1, "the resent key was not persisted");
    PlatformX_IO_Free(px);

    RSCache_Dat2DiskFree(g_full_disk);
    g_full_disk = NULL;
    unsetenv("TORIRS_DERIVED_DIR");
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", derived);
    if( system(cmd) != 0 )
        abort();
}
#endif

/* ---- two runners at once ------------------------------------------------- */

struct Runner
{
    char const* dir;
    struct RSCache const* profile;
    struct AssetKey keys[K_COUNT];
    struct Result game;
    int rounds;
    int failures;
};

static void*
runner_thread(void* ud)
{
    struct Runner* r = ud;

    for( int i = 0; i < r->rounds; i++ )
    {
        struct Result w;

        worker_run(r->dir, r->profile, r->keys, &w, NULL);
        for( int k = 0; k < K_COUNT; k++ )
            if( w.outcome[k] != ASSET_OUTCOME_LANDED || w.digest[k] != r->game.digest[k] )
                r->failures++;
    }
    return NULL;
}

#endif

static int
model_for_test(void)
{
    struct RSCache_ReferenceTable* models = RSCache_Dat2DiskReferenceTable(g_full_disk, g_model_table);

    assert(models);
    for( int id = 1000; id < models->archive_count; id++ )
        if( RSCache_ReferenceTableHasArchive(models, id) )
            return id;
    abort();
}

#if !defined(__EMSCRIPTEN__)

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";
    char const* emit = NULL;
    int two_runners = 0;
    char path[1024];
    char sparse_dir[1100];
    struct RSCache profile;
    struct AssetKey keys[K_COUNT];
    struct Result game;
    struct RSCache_RecordAddress addr;
    struct RSCache_ReferenceTable* maps;

    for( int i = 2; i < argc; i++ )
    {
        if( strcmp(argv[i], "--emit") == 0 && i + 1 < argc )
            emit = argv[++i];
        else if( strcmp(argv[i], "--two-runners") == 0 )
            two_runners = 1;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    snprintf(path, sizeof(path), "%s/cache.osrs242", root);
    g_full_disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !g_full_disk )
    {
        printf("FAIL %s: not present\n", path);
        return 1;
    }
    if( !RSCache_ProfileByName("osrs242", &profile) )
        abort();
    RSCache_Dat2DiskSetProfile(g_full_disk, &profile);
    assert(!RSCache_MapLocsEncrypted(&profile));
    g_maps_table = RSCache_Dat2DiskTableForGame(profile.game, RSCACHE_DAT2_TABLE_MAPS);
    g_model_table = RSCache_Dat2DiskTableForGame(profile.game, RSCACHE_DAT2_TABLE_MODELS);
    g_configs_table = RSCache_Dat2DiskTableForGame(profile.game, RSCACHE_DAT2_TABLE_CONFIGS);
    addr = RSCache_RecordAddressFor(&profile, RSCACHE_TYPE_LOC);
    assert(addr.group_shift == 0);
    g_loc_group = addr.group;
    maps = RSCache_Dat2DiskReferenceTable(g_full_disk, g_maps_table);
    assert(maps);
    g_terrain_archive = name_archive(maps, "m%d_%d", MAP_X, MAP_Z);
    g_scenery_archive = name_archive(maps, "l%d_%d", MAP_X, MAP_Z);
    assert(g_terrain_archive >= 0);
    assert(g_scenery_archive >= 0);
    g_model_id = model_for_test();
    keys_make(keys, g_model_id);
    printf("TEST: worker load executor, cache.osrs242: square %d,%d (m %d, l %d), loc %d (group %d/%d), model %d\n",
        MAP_X, MAP_Z, g_terrain_archive, g_scenery_archive, LOC_ID, g_configs_table, g_loc_group, g_model_id);

#if defined(WORKER_IO_EXEC_NO_GAME_THREAD)
    /* The ThreadSanitizer build links no game-thread executor (it would bring
     * the window layer and SDL, which a sanitizer binary does not start
     * with): the reference is one runner alone, which the plain build of this
     * test proves equal to the game thread's. */
    worker_run(path, &profile, keys, &game, NULL);
    print_result("one runner", &game);
#else
    run_game_thread(&profile, keys, &game);
    print_result("game thread", &game);
#endif

    if( two_runners )
    {
        struct Runner a;
        struct Runner b;
        pthread_t ta;
        pthread_t tb;

        memset(&a, 0, sizeof(a));
        a.dir = path;
        a.profile = &profile;
        memcpy(a.keys, keys, sizeof(keys));
        a.game = game;
        a.rounds = 8;
        b = a;
        pthread_create(&ta, NULL, runner_thread, &a);
        pthread_create(&tb, NULL, runner_thread, &b);
        pthread_join(ta, NULL);
        pthread_join(tb, NULL);
        CHECK(a.failures == 0 && b.failures == 0, "two runners: %d and %d keys differed from the game thread's",
            a.failures, b.failures);
        printf("  two runners: %d rounds each, %d + %d keys differing\n", a.rounds, a.failures, b.failures);
    }
    else
    {
        for( int v = 0; v < V_PLAIN_COUNT; v++ )
        {
            struct Result w;
            struct ToriPlatform_WorkerIOExecStats st;
            char const* dir = path;

            g_variant = v;
            if( v != V_FULL )
            {
                snprintf(sparse_dir, sizeof(sparse_dir), "%s/worker_io_exec_%s_%d", P_tmpdir, k_variant_names[v],
                    (int)getpid());
                make_sparse(sparse_dir);
                dir = sparse_dir;
            }
            worker_run(dir, &profile, keys, &w, &st);
            print_result(k_variant_names[v], &w);
            printf("  %-14s exec: %u reads, %u landed, %u not resident, %u failed\n", "", st.reads, st.landed,
                st.not_resident, st.failed);
            compare("native", v, &game, &w);
            if( v != V_FULL )
            {
                char cmd[1200];

                snprintf(cmd, sizeof(cmd), "rm -rf '%s'", sparse_dir);
                if( system(cmd) != 0 )
                    abort();
            }
        }
    }
    {
        FILE* f = emit ? fopen(emit, "w") : NULL;
#if !defined(WORKER_IO_EXEC_NO_GAME_THREAD)
        struct Result game_enc;
#endif

        assert(!emit || f);
        if( f )
        {
            fprintf(f, "%d\n", g_model_id);
            for( int k = 0; k < K_COUNT; k++ )
                fprintf(f, "%d %llu\n", game.outcome[k], (unsigned long long)game.digest[k]);
        }
        RSCache_Dat2DiskFree(g_full_disk);
        g_full_disk = NULL;
#if !defined(WORKER_IO_EXEC_NO_GAME_THREAD)
        if( !two_runners )
        {
            encrypted_phase(root, &game_enc);
            if( f )
            {
                fprintf(f, "%d\n", g_model_id);
                for( int k = 0; k < K_COUNT; k++ )
                    fprintf(f, "%d %llu\n", game_enc.outcome[k], (unsigned long long)game_enc.digest[k]);
            }
        }
#endif
        if( f )
            fclose(f);
    }
    if( g_failures )
    {
        printf("worker_io_exec_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("worker_io_exec_test: OK\n");
    return 0;
}

#endif

#if defined(__EMSCRIPTEN__)

/* ---- wasm: the variants, stepped from JavaScript (worker_io_exec_test.js) -- */

static char g_root[1024];
static struct RSCache g_profile;
static struct AssetKey g_keys[K_COUNT];
static struct Result g_game;
/* The encrypted square's game-thread result (the native run's second section). */
static struct Result g_game_enc;
static int g_enc_model = -1;
static int g_enc_open;
static struct Side g_side;
static struct ToriPlatform_WorkerIOExec* g_exec;

/* Setup: the cache (NODERAWFS), the keys, and the game thread's result the
 * native run wrote (`--expect <file>`). */
int
main(
    int argc,
    char** argv)
{
    char path[1100];
    char const* expect = NULL;
    struct RSCache_RecordAddress addr;
    struct RSCache_ReferenceTable* maps;
    FILE* f;
    int expect_model = -1;

    snprintf(g_root, sizeof(g_root), "%s", argc > 1 ? argv[1] : "..");
    for( int i = 2; i < argc; i++ )
        if( strcmp(argv[i], "--expect") == 0 && i + 1 < argc )
            expect = argv[++i];
    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    snprintf(path, sizeof(path), "%s/cache.osrs242", g_root);
    g_full_disk = RSCache_Dat2DiskNewFromDirectory(path);
    assert(g_full_disk);
    if( !RSCache_ProfileByName("osrs242", &g_profile) )
        abort();
    RSCache_Dat2DiskSetProfile(g_full_disk, &g_profile);
    g_maps_table = RSCache_Dat2DiskTableForGame(g_profile.game, RSCACHE_DAT2_TABLE_MAPS);
    g_model_table = RSCache_Dat2DiskTableForGame(g_profile.game, RSCACHE_DAT2_TABLE_MODELS);
    g_configs_table = RSCache_Dat2DiskTableForGame(g_profile.game, RSCACHE_DAT2_TABLE_CONFIGS);
    addr = RSCache_RecordAddressFor(&g_profile, RSCACHE_TYPE_LOC);
    g_loc_group = addr.group;
    maps = RSCache_Dat2DiskReferenceTable(g_full_disk, g_maps_table);
    assert(maps);
    g_terrain_archive = name_archive(maps, "m%d_%d", MAP_X, MAP_Z);
    g_scenery_archive = name_archive(maps, "l%d_%d", MAP_X, MAP_Z);
    g_model_id = model_for_test();
    keys_make(g_keys, g_model_id);
    assert(expect);
    f = fopen(expect, "r");
    assert(f);
    if( fscanf(f, "%d", &expect_model) != 1 )
        abort();
    CHECK(expect_model == g_model_id, "wasm picked model %d, native %d", g_model_id, expect_model);
    for( int k = 0; k < K_COUNT; k++ )
    {
        unsigned long long d = 0;

        if( fscanf(f, "%d %llu", &g_game.outcome[k], &d) != 2 )
            abort();
        g_game.digest[k] = d;
    }
    if( fscanf(f, "%d", &g_enc_model) != 1 )
        abort();
    for( int k = 0; k < K_COUNT; k++ )
    {
        unsigned long long d = 0;

        if( fscanf(f, "%d %llu", &g_game_enc.outcome[k], &d) != 2 )
            abort();
        g_game_enc.digest[k] = d;
    }
    fclose(f);
    printf("TEST (wasm): worker load executor through the browser harness's pool, cache.osrs242: square %d,%d, "
           "loc %d, model %d\n",
        MAP_X, MAP_Z, LOC_ID, g_model_id);
    print_result("game thread", &g_game);
    return 0;
}

EMSCRIPTEN_KEEPALIVE void
wtest_begin(int variant)
{
    /* The encrypted variants run on the older cache. */
    if( variant >= E_KEYED && !g_enc_open )
    {
        RSCache_Dat2DiskFree(g_full_disk);
        cache_open(g_root, ENC_CACHE, &g_profile, g_keys);
        CHECK(g_model_id == g_enc_model, "wasm picked model %d on cache.%s, native %d", g_model_id, ENC_CACHE,
            g_enc_model);
        g_game = g_game_enc;
        g_enc_open = 1;
        printf("TEST (wasm): the encrypted square, cache.%s: square %d,%d, key %08x...\n", ENC_CACHE, MAP_X, MAP_Z,
            (unsigned)g_enc_key[0]);
        print_result("game thread", &g_game);
    }
    g_variant = variant;
    side_init(&g_side, &g_profile);
    /* The browser's store is the module's (here the page reader the script
     * installs); the directory is a label. */
    g_exec = ToriPlatform_WorkerIOExec_New(g_root, &g_profile);
    driver_init(&g_side.driver, g_side.assets, g_keys);
    ToriRS_TaskQueue_Add(g_side.queue, &g_side.driver.task);
}

/* 1: more (await, then step again); 0: done; -1: stuck. */
EMSCRIPTEN_KEEPALIVE int
wtest_step(void)
{
    return pump_worker(&g_side, g_exec);
}

EMSCRIPTEN_KEEPALIVE int
wtest_in_flight(void)
{
    return ToriPlatform_WorkerIOExec_InFlight(g_exec);
}

EMSCRIPTEN_KEEPALIVE void
wtest_end(
    int variant,
    int stuck)
{
    struct Result w;
    struct ToriPlatform_WorkerIOExecStats st = ToriPlatform_WorkerIOExec_Stats(g_exec);

    CHECK(!stuck, "wasm %s: the worker side's queue is stuck", k_variant_names[variant]);
    side_result(&g_side, &w);
    print_result(k_variant_names[variant], &w);
    printf("  %-14s exec: %u reads, %u landed, %u not resident, %u failed\n", "", st.reads, st.landed,
        st.not_resident, st.failed);
    compare("wasm", variant, &g_game, &w);
    if( variant == E_BADKEY )
        CHECK(st.not_resident == 0 && st.failed >= 1, "wasm enc_badkey: %u not resident, %u failed", st.not_resident,
            st.failed);
    side_free(&g_side);
    ToriPlatform_WorkerIOExec_Free(g_exec);
    g_exec = NULL;
}

EMSCRIPTEN_KEEPALIVE int
wtest_finish(void)
{
    RSCache_Dat2DiskFree(g_full_disk);
    if( g_failures )
    {
        printf("worker_io_exec_test (wasm): %d FAILED\n", g_failures);
        return 1;
    }
    printf("worker_io_exec_test (wasm): OK\n");
    return 0;
}

#endif
