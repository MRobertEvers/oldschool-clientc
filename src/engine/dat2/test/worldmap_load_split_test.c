/*
 * The world map loads in two halves (struct ToriRS_WorldMapAreas): the areas
 * inline (the boot's load), then the composite -- read and decoded by a
 * worker pair (taskworker/taskworker_worldmap_decode.h) whose client is on the
 * compute queue -- filled into the same areas in place.
 *
 * task_dat2_worldmap_load.c: the map editor's Square map (and the game's
 * world map, through the assets table) loads table 19 with ONE task on the
 * provider's asset queue -- the App's parallel queue, which is drained every
 * frame and pays its processor time out of that frame. Decoding every map
 * area, its icons and its overview PNG is 8.8-8.9 ms of processor time in one
 * step against the osrs242 cache, which the frame contract's compute check
 * names and which aborted the map editor under TORIRS_QUEUE_CONTRACT_STRICT=1
 * the moment its Square map panel opened. Against the real caches (osrs242
 * and osrs243), inline (no thread may be used), with the worker thread
 * allowed, with a store that holds nothing, and in a session given no worker,
 * this checks:
 *
 *   - the decode's client is a task on the compute queue, never on the asset
 *     queue, and the load reads nothing there itself;
 *   - it stops when its slice is spent (it runs across several slices);
 *   - THE LONGEST STEP: with a real clock and every background slice already
 *     over when it is given, each background step is one bounded unit of
 *     work, its inline half's included (the overview PNGs decode in steps);
 *   - with the thread allowed the detached client converses on the thread
 *     (TaskWorker_Threaded_WorldMapDecode) and the game thread only copies the
 *     parts in; with nothing stored the half says MISSING and the client
 *     reads both archives and opens again on the thread;
 *   - with no thread (frame-locked, or no worker given) the direct decode
 *     (TaskWorker_Inline_WorldMapDecode) answers MISSING, the client reads
 *     both archives and opens it again with them, and NOTHING is serialized:
 *     no block is made, no serialized placement opened;
 *   - the areas half alone: published, cheap, with no composite data and the
 *     map not "loaded";
 *   - the provider holds the world map afterwards, every area of it, with the
 *     surface, icons and overview textures attached to the SAME records, and
 *     they are byte for byte today's decode's (every file decoded in one call
 *     here, straight from the disk) and the same in every run: threaded ==
 *     inline;
 *   - the loading bar (the provider's composite percent) is short of 100
 *     while the decode runs and 100 when it is done;
 *   - nothing is left on either queue.
 *
 *   make -C src test-worldmap-load
 */

#include "asyncio.h"
#include "cache/rscache_io.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/png_decode.h"
#include "engine/torirs_types.h"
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

/* This thread's processor time in microseconds: the runners' own step
 * measurement (longest_step_us) is then the work a step did, not the time a
 * loaded machine took to give it. */
static uint64_t
cpu_now(void* data)
{
    struct timespec ts;

    (void)data;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

/* The compute check's threshold on the parallel queue (task_runner.h,
 * TORIRS_QUEUE_CONTRACT_COMPUTE_MS default), and the bound a step of the
 * background decode is held to: under the deferred queue's 4 ms unit limit
 * with room to spare. A step is one area's composite or a 256 KB piece of an
 * overview PNG (PngDecode_Steps): area 0's overview, 389 KB and the whole
 * surface, was a single 4.4-7 ms PngDecode_Rgb that no step boundary could
 * cut, over the unit limit, until it was decoded in steps (about 1.1 ms the
 * longest). That bound is an optimised build's (OPT=1; an OPT=0 build is
 * about twice as slow), so an unoptimised build reports the longest
 * background step and does not hold it to one. */
#define LONGEST_READ_STEP_US 4000
#define LONGEST_DECODE_STEP_US 2500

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
    int role)
{
    memset(runner, 0, sizeof(*runner));
    runner->queue = ToriRS_TaskQueue_New();
    runner->io = ToriRS_IOBatch_New();
    runner->px = px;
    runner->role = role;
    runner->parallel = 1;
    TaskRunner_SetClock(runner, cpu_now, NULL);
    /* Measures every step (longest_step_us) without naming any. */
    TaskProf_SetSlowTask(runner, UINT64_MAX / 2);
}

static void
runner_free(struct TaskRunner* runner)
{
    ToriRS_TaskQueue_Free(runner->queue);
    ToriRS_IOBatch_Free(runner->io);
}

/* Every area's composite half, counted: (regions, icons, overviews). */
static void
count_composite(
    struct ToriRS_WorldMapAreas const* areas,
    int* regions,
    int* icons,
    int* overviews)
{
    *regions = 0;
    *icons = 0;
    *overviews = 0;
    for( int i = 0; areas && i < areas->count; i++ )
    {
        if( areas->areas[i].region_sources )
            (*regions)++;
        if( areas->areas[i].icons )
            (*icons)++;
        if( areas->areas[i].overview_pixels )
            (*overviews)++;
    }
}

/* ---- the composite, hashed ------------------------------------------------- */

static uint32_t
fnv(
    uint32_t h,
    void const* bytes,
    size_t size)
{
    unsigned char const* p = bytes;

    for( size_t i = 0; i < size; i++ )
    {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static uint32_t
fnv_int(
    uint32_t h,
    int v)
{
    return fnv(h, &v, sizeof(v));
}

/* One area's composite half: its regions, its icons, its overview. */
static uint32_t
hash_area(
    uint32_t h,
    int id,
    int region_count,
    int const* regions13,
    int icon_count,
    int const* icons3,
    int width,
    int height,
    uint32_t const* pixels)
{
    h = fnv_int(h, id);
    h = fnv_int(h, region_count);
    if( region_count > 0 )
        h = fnv(h, regions13, (size_t)region_count * 13 * sizeof(int));
    h = fnv_int(h, icon_count);
    if( icon_count > 0 )
        h = fnv(h, icons3, (size_t)icon_count * 3 * sizeof(int));
    h = fnv_int(h, pixels ? width : 0);
    h = fnv_int(h, pixels ? height : 0);
    if( pixels )
        h = fnv(h, pixels, (size_t)width * (size_t)height * sizeof(uint32_t));
    return h;
}

/* Every area of the provider's map, in its order. */
static uint32_t
hash_areas(struct ToriRS_WorldMapAreas const* areas)
{
    uint32_t h = 2166136261u;

    for( int i = 0; areas && i < areas->count; i++ )
    {
        struct ToriRS_WorldMapArea const* a = &areas->areas[i];

        /* ToriRS_WorldMapRegionSource and ToriRS_WorldMapIcon are 13 and 3
         * ints, in the order the reference below writes them. */
        h = hash_area(h, a->id, a->region_source_count, (int const*)a->region_sources, a->icon_count,
            (int const*)a->icons, a->overview_width, a->overview_height, a->overview_pixels);
    }
    return h;
}

/*
 * TODAY'S DECODE, in one call per file: what Dat2WorldMapDecode did on the
 * game thread before it was a worker pair (every "compositemap" file through
 * the rscache decode, every "compositetexture" PNG through PngDecode_Steps,
 * opaque), straight from the disk, and hashed over the same areas in the same
 * order as hash_areas.
 */
static int
resolve_archive(
    struct RSCache_ReferenceTable* table,
    char const* name,
    int fallback)
{
    int const hash = RSCache_ArchiveNameHashDat2((char*)name);

    for( int i = 0; i < table->archive_count; i++ )
        if( RSCache_ReferenceTableIdentifier(table, i) == hash )
            return i;
    if( fallback < table->archive_count && RSCache_ReferenceTableHasArchive(table, fallback) )
        return fallback;
    return -1;
}

static struct RSCache_FileList*
load_files(
    struct RSCache_Dat2Disk* disk,
    struct RSCache_ReferenceTable* table,
    int disk_table,
    int archive_id,
    int** ids_out,
    int* count_out)
{
    struct RSCache_Dat2DiskArchive* archive;
    struct RSCache_FileList* files = NULL;

    *ids_out = NULL;
    *count_out = 0;
    if( archive_id < 0 )
        return NULL;
    archive = RSCache_Dat2DiskArchiveNewLoad(disk, disk_table, archive_id);
    if( !archive )
        return NULL;
    if( RSCache_Dat2DiskArchiveInitMetadataFromTable(table, archive) && archive->file_count > 0 )
    {
        files = RSCache_FileListNewFromDecode(archive->data, archive->data_size, archive->file_count);
        if( files )
        {
            *ids_out = malloc((size_t)files->file_count * sizeof(int));
            assert(*ids_out);
            memcpy(*ids_out, archive->file_ids, (size_t)files->file_count * sizeof(int));
            *count_out = files->file_count;
        }
    }
    RSCache_Dat2DiskArchiveFree(archive);
    return files;
}

static uint32_t
reference_hash(
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile,
    struct ToriRS_WorldMapAreas const* areas,
    int* overviews_out)
{
    int const disk_table = RSCache_Dat2DiskTableId(disk, RSCACHE_DAT2_TABLE_WORLDMAP);
    struct RSCache_ReferenceTable* table = RSCache_Dat2DiskReferenceTable(disk, disk_table);
    int* cids;
    int* tids;
    int ccount;
    int tcount;
    struct RSCache_FileList* cfiles;
    struct RSCache_FileList* tfiles;
    uint32_t h = 2166136261u;

    assert(table);
    cfiles = load_files(disk, table, disk_table, resolve_archive(table, "compositemap", 1), &cids, &ccount);
    tfiles = load_files(disk, table, disk_table, resolve_archive(table, "compositetexture", 2), &tids, &tcount);
    *overviews_out = 0;
    for( int i = 0; areas && i < areas->count; i++ )
    {
        int const id = areas->areas[i].id;
        struct RSCache_WorldMapArea entry;
        int* regions13 = NULL;
        int* icons3 = NULL;
        uint32_t* pixels = NULL;
        int width = 0;
        int height = 0;

        memset(&entry, 0, sizeof(entry));
        for( int c = 0; c < ccount; c++ )
            if( cids[c] == id )
            {
                RSCache_WorldMapAreaDecodeIconsInplace(
                    &entry, cfiles->files[c], cfiles->file_sizes[c], RSCache_WorldMapFlags(profile));
                break;
            }
        for( int t = 0; t < tcount; t++ )
            if( tids[t] == id )
            {
                struct PngDecodeSteps png;

                memset(&png, 0, sizeof(png));
                if( PngDecode_StepsBegin(
                        &png, ToriMem_Assets(), tfiles->files[t], tfiles->file_sizes[t], PNG_DECODE_ALPHA_OPAQUE) &&
                    PngDecode_StepsRun(&png, (size_t)1 << 30) == PNG_DECODE_STEP_DONE )
                {
                    PngDecode_StepsTake(&png, &width, &height, &pixels);
                    (*overviews_out)++;
                }
                PngDecode_StepsEnd(&png);
                break;
            }
        if( entry.region_count > 0 )
        {
            regions13 = malloc((size_t)entry.region_count * 13 * sizeof(int));
            assert(regions13);
            for( int r = 0; r < entry.region_count; r++ )
            {
                struct RSCache_WorldMapRegion const* g = &entry.regions[r];
                int const v[13] = { g->kind, g->min_plane, g->planes, g->src_region_x, g->src_region_y,
                    g->src_chunk_x, g->src_chunk_y, g->dst_region_x, g->dst_region_y, g->dst_chunk_x,
                    g->dst_chunk_y, g->group_id, g->file_id };
                memcpy(regions13 + r * 13, v, sizeof(v));
            }
        }
        if( entry.icon_count > 0 )
        {
            icons3 = malloc((size_t)entry.icon_count * 3 * sizeof(int));
            assert(icons3);
            for( int k = 0; k < entry.icon_count; k++ )
            {
                icons3[k * 3 + 0] = entry.icons[k].element;
                icons3[k * 3 + 1] = entry.icons[k].coord;
                icons3[k * 3 + 2] = entry.icons[k].hidden ? 1 : 0;
            }
        }
        h = hash_area(h, id, entry.region_count, regions13, entry.icon_count, icons3, width, height, pixels);
        free(regions13);
        free(icons3);
        ToriMem_Free(ToriMem_Assets(), pixels);
        RSCache_WorldMapAreaFreeInplace(&entry);
    }
    RSCache_FileListFree(cfiles);
    RSCache_FileListFree(tfiles);
    free(cids);
    free(tids);
    return h;
}

/* ---- one load -------------------------------------------------------------- */

enum WorldMapRun
{
    /* No thread may be used (a frame-locked run): TaskWorker_Inline, the
     * direct decode in the client's steps. */
    RUN_INLINE = 0,
    /* A worker thread is allowed: the detached client's half runs there. */
    RUN_THREAD,
    /* A thread is allowed and the store holds nothing: the half answers
     * MISSING, the client reads both archives (as the load did) and opens
     * again on the thread with their bytes. */
    RUN_MISSING,
    /* A thread is allowed and the platform gives no worker (TORIRS_WORKERS=0):
     * TaskWorker_Inline, as RUN_INLINE. */
    RUN_NO_WORKER,
    RUN_COUNT,
};

static char const* const g_run_names[] = { "inline", "worker thread allowed", "the store holds nothing",
    "no worker given" };

static uint32_t g_hash[RUN_COUNT];
static int g_have[RUN_COUNT];

static void
run_load(
    char const* root,
    char const* cache_name,
    char const* profile_name,
    int run)
{
    char path[1024];
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct PlatformX_IO* px;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct TaskRunner parallel;
    struct TaskRunner background;
    struct ToriRS_TriggerState triggers;
    struct TaskWorker_Service* workers;
    struct TaskWorker_StoreConfig store;
    struct ToriRS_WorldMapAreas* areas;
    struct ToriRS_WorldMapArea const* first_area;
    struct TaskWorker_Stats const* stats;
    uint64_t pump_ms = 1000;
    int const threads = run != RUN_INLINE;
    uint64_t blocks_before;
    uint64_t blocks_made;
    int frames = 0;
    int steps = 0;
    int decode_on_asset_queue = 0;
    int decode_seen_frames = 0;
    int regions = 0;
    int icons = 0;
    int textured = 0;
    int ref_overviews = 0;
    uint64_t areas_us;
    uint64_t decode_us = 0;
    uint32_t hash;
    uint32_t ref;

    printf("TEST: %s world map (%s): the areas inline, then the composite: a worker pair whose client is on the "
           "compute queue, filled into the same areas\n",
        cache_name, g_run_names[run]);
    snprintf(path, sizeof(path), "%s/%s", root, cache_name);
    disk = RSCache_Dat2DiskNewFromDirectory(path);
    if( !disk )
    {
        printf("   SKIP %s: not present\n", path);
        return;
    }
    if( !RSCache_ProfileByName(profile_name, &profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, &profile);
    px = PlatformX_IO_New();
    assert(px);
    PlatformX_IO_InitDat2Disk(px, disk);

    runner_init(&parallel, px, TASK_RUNNER_ROLE_PARALLEL);
    runner_init(&background, px, TASK_RUNNER_ROLE_BACKGROUND);
    /* One runner's queues, as the App's (App_Init): the load parks on the
     * asset queue for the decode it joined on the compute queue, whose end
     * drops the join in the same trigger state. */
    ToriRS_TriggerState_Init(&triggers);
    ToriRS_TaskQueue_SetTriggers(parallel.queue, &triggers);
    ToriRS_TaskQueue_SetTriggers(background.queue, &triggers);
    /* The App's compute queue is its deferred queue: what is on it is
     * detached, and only a detached client may get the worker thread. */
    ToriRS_TaskQueue_SetDeferred(background.queue);
    if( run == RUN_NO_WORKER )
        setenv("TORIRS_WORKERS", "0", 1);
    memset(&store, 0, sizeof(store));
    if( run != RUN_MISSING )
    {
        store.epoch = RSCACHE_EPOCH_DAT2;
        snprintf(store.dir, sizeof(store.dir), "%s", path);
    }
    workers = TaskWorker_ServiceNew(&store);
    parallel.io->workers = workers;
    background.io->workers = workers;
    TaskWorker_ServicePump(workers, threads, pump_ms);
    bc = dat2_buildcache_new();
    provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetProfile(provider, &profile);
    CacheProvider_SetAssetQueue(provider, parallel.queue);
    CacheProvider_SetComputeQueue(provider, background.queue);

    /* ---- the areas half: what the boot loads (app_boot.c) ---- */
    ToriRS_TaskQueue_Add(parallel.queue, CreateTask_WorldMapAreasLoad(provider));
    (void)TaskRunner_PumpToStandstill(&parallel, 1 << 20, &steps);
    areas_us = parallel.prof.longest_step_us;
    areas = CacheProvider_WorldMapAreasGet(provider);
    count_composite(areas, &regions, &icons, &textured);
    printf("   areas: %d area(s) in %d step(s), the longest %.3f ms; composite regions/icons/overviews %d/%d/%d\n",
        areas ? areas->count : 0, steps, (double)areas_us / 1000.0, regions, icons, textured);
    CHECK(!parallel.queue->head && !background.queue->head, "the areas load left work queued");
    CHECK(areas && areas->count > 1, "the areas load published no areas");
    CHECK(areas && !areas->composite_loaded, "the areas load said the composite is loaded");
    CHECK(!CacheProvider_WorldMapGet(provider), "the whole map is reported before its composite half");
    CHECK(regions == 0 && icons == 0 && textured == 0, "the areas half carries composite data");
    CHECK(CacheProvider_WorldMapCompositePercent(provider) == 0, "the loading bar moved before any load");
    CHECK(areas_us < LONGEST_READ_STEP_US,
        "the areas load computed %.3f ms in one step (the compute check's threshold is %.3f ms)",
        (double)areas_us / 1000.0, LONGEST_READ_STEP_US / 1000.0);
    CHECK(!CreateTask_WorldMapAreasLoad(provider), "a second areas load was made with the areas resident");
    first_area = areas ? &areas->areas[0] : NULL;

    /* ---- the composite half: the assets table's ASSET_CONFIG_WORLDMAP ---- */
    /* Where the editor's Square map puts it (app_map_editor.c), and where the
     * assets table's loader puts it (app_assets.c): the asset queue. */
    parallel.prof.longest_step_us = 0;
    parallel.prof.longest_step_name[0] = '\0';
    blocks_before = TaskWorker_Threaded_BlocksMade();
    ToriRS_TaskQueue_Add(parallel.queue, CreateTask_WorldMapLoad(provider));

    /* Frames: the replies landed, the asset queue drained, then the compute
     * queue given a slice that is already over (guarantee 1: every ready task
     * still gets one step, so each background step is one unit of its work,
     * its inline half's included). */
    while( (parallel.queue->head || background.queue->head) && frames < 100000 )
    {
        TaskWorker_ServicePump(workers, threads, ++pump_ms);
        (void)TaskRunner_PumpToStandstill(&parallel, 1 << 20, &steps);
        if( queue_has(parallel.queue, "Dat2WorldMapDecode") )
            decode_on_asset_queue = 1;
        if( queue_has(background.queue, "Dat2WorldMapDecode") )
        {
            decode_seen_frames++;
            /* Not filled until its last step: the map is not loaded while
             * the decode runs, and the bar is short of full. */
            CHECK(!CacheProvider_WorldMapGet(provider), "the map was reported loaded mid-decode");
            CHECK(CacheProvider_WorldMapCompositePercent(provider) >= 0 &&
                      CacheProvider_WorldMapCompositePercent(provider) < 100,
                "the loading bar read %d mid-decode", CacheProvider_WorldMapCompositePercent(provider));
        }
        {
            uint64_t const t0 = cpu_now(NULL);
            (void)TaskRunner_RunUntil(&background, t0);
            decode_us += cpu_now(NULL) - t0;
        }
        /* The thread's turn: a frame's worth of the game thread's time. */
        if( threads )
        {
            struct timespec const nap = { 0, 200000 };
            nanosleep(&nap, NULL);
        }
        frames++;
    }

    stats = TaskWorker_ServiceStats(workers);
    blocks_made = TaskWorker_Threaded_BlocksMade() - blocks_before;
    count_composite(CacheProvider_WorldMapAreasGet(provider), &regions, &icons, &textured);
    hash = hash_areas(CacheProvider_WorldMapAreasGet(provider));
    ref = reference_hash(disk, &profile, CacheProvider_WorldMapAreasGet(provider), &ref_overviews);
    printf("   composite: %d frame(s); the client on the compute queue across %d; regions/icons/overviews on "
           "%d/%d/%d area(s)\n",
        frames, decode_seen_frames, regions, icons, textured);
    printf("   conversations: opens %d inline, %d thread, %d serialized; replies on the thread %d (dropped %d); "
           "restarts %d; blocks made %llu\n",
        stats->opens_inline, stats->opens_thread, stats->opens_serial, stats->replies_thread, stats->replies_dropped,
        stats->restarts, (unsigned long long)blocks_made);
    printf("   the game thread's processor time on the compute queue, across its steps: %.3f ms\n",
        (double)decode_us / 1000.0);
    printf("   longest read step on the parallel queue %.3f ms (%s); longest background step %.3f ms (%s)\n",
        (double)parallel.prof.longest_step_us / 1000.0,
        parallel.prof.longest_step_name[0] ? parallel.prof.longest_step_name : "-",
        (double)background.prof.longest_step_us / 1000.0,
        background.prof.longest_step_name[0] ? background.prof.longest_step_name : "-");
    printf("   areas hashed fnv1a %08x; today's decode, one call per file, %08x\n", hash, ref);

    CHECK(!parallel.queue->head && !background.queue->head, "work left after %d frames", frames);
    for( struct ToriRS_Task const* t = parallel.queue->head; t; t = t->next )
        printf("   left on the asset queue: %s\n", t->name);
    for( struct ToriRS_Task const* t = background.queue->head; t; t = t->next )
        printf("   left on the compute queue: %s\n", t->name);
    CHECK(!decode_on_asset_queue, "the decode ran on the asset queue");
    CHECK(decode_seen_frames > 1,
        "the decode was on the compute queue for %d frame(s), not sliced across several",
        decode_seen_frames);
    CHECK(parallel.prof.longest_step_us < LONGEST_READ_STEP_US,
        "a step on the asset queue computed %.3f ms (the compute check's threshold is %.3f ms)",
        (double)parallel.prof.longest_step_us / 1000.0, LONGEST_READ_STEP_US / 1000.0);
#if defined(__OPTIMIZE__)
    CHECK(background.prof.longest_step_us < LONGEST_DECODE_STEP_US,
        "a background step took %.3f ms (bound %.3f ms)", (double)background.prof.longest_step_us / 1000.0,
        LONGEST_DECODE_STEP_US / 1000.0);
#endif
    if( run == RUN_THREAD || run == RUN_MISSING )
    {
        /* The MISSING run opens twice: the store missed, then with the bytes. */
        CHECK(stats->opens_thread == (run == RUN_MISSING ? 2 : 1) && stats->opens_inline == 0 &&
                  stats->opens_serial == 0,
            "the detached client did not converse on the thread (opens %d inline, %d thread, %d serialized)",
            stats->opens_inline, stats->opens_thread, stats->opens_serial);
        CHECK(stats->replies_dropped == 0 && stats->restarts == 0 && stats->lost == 0,
            "the thread conversation dropped %d, restarted %d, lost %d", stats->replies_dropped, stats->restarts,
            stats->lost);
        /* Its whole decode is the thread's: the game thread only copies the
         * parts in. */
        CHECK(run != RUN_THREAD || decode_us < 4000, "the game thread spent %.3f ms on a thread's decode",
            (double)decode_us / 1000.0);
    }
    else
    {
        /* The direct decode has no store: it asks for the archives (MISSING),
         * and the client opens it again with them. Nothing serialized. */
        CHECK(stats->opens_thread == 0 && stats->opens_serial == 0 && stats->opens_inline == 2,
            "opens %d inline, %d thread, %d serialized", stats->opens_inline, stats->opens_thread,
            stats->opens_serial);
        CHECK(stats->sends_thread == 0 && stats->sends_serial == 0, "%d thread and %d serialized sends",
            stats->sends_thread, stats->sends_serial);
        CHECK(blocks_made == 0, "%llu block(s) made with no thread", (unsigned long long)blocks_made);
        CHECK(TaskWorker_ServiceInlineProgramMade(workers) == 0, "the serialized placement's program was made");
        CHECK(run != RUN_NO_WORKER || stats->no_worker == 1, "no_worker %d", stats->no_worker);
    }
    /* Filled in place: the same object, the same records. */
    CHECK(CacheProvider_WorldMapGet(provider) == areas, "the composite replaced the areas object");
    CHECK(areas && first_area == &areas->areas[0], "an area record moved");
    CHECK(areas && areas->composite_loaded, "the composite half is not marked loaded");
    CHECK(CacheProvider_WorldMapCompositePercent(provider) == 100, "the loading bar is not full");
    CHECK(regions > 1, "the areas have no surface (%d)", regions);
    CHECK(icons > 1, "the areas have no icons (%d)", icons);
    CHECK(textured > 0, "no area has its overview texture");
    CHECK(textured == ref_overviews, "%d overviews attached, today's decode makes %d", textured, ref_overviews);
    CHECK(hash == ref, "the areas (%08x) are not today's decode's (%08x)", hash, ref);
    CHECK(!CreateTask_WorldMapLoad(provider), "a second whole load was made with the map resident");
    g_hash[run] = hash;
    g_have[run] = 1;

    dat2_buildcache_free(bc);
    runner_free(&parallel);
    runner_free(&background);
    TaskWorker_ServiceFree(workers);
    PlatformX_IO_Free(px);
    RSCache_Dat2DiskFree(disk);
    if( run == RUN_NO_WORKER )
        unsetenv("TORIRS_WORKERS");
}

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";
    static char const* const caches[][2] = {
        { "cache.osrs242", "osrs242" },
        { "cache.osrs243", "osrs243" },
    };

    for( int c = 0; c < 2; c++ )
    {
        memset(g_have, 0, sizeof(g_have));
        for( int run = RUN_INLINE; run < RUN_COUNT; run++ )
            run_load(root, caches[c][0], caches[c][1], run);
        /* The same bytes in every run: threaded == inline. */
        CHECK(!g_have[RUN_THREAD] || !g_have[RUN_INLINE] || g_hash[RUN_THREAD] == g_hash[RUN_INLINE],
            "%s: the thread's areas %08x are not inline's %08x", caches[c][0], g_hash[RUN_THREAD],
            g_hash[RUN_INLINE]);
        CHECK(!g_have[RUN_MISSING] || !g_have[RUN_INLINE] || g_hash[RUN_MISSING] == g_hash[RUN_INLINE],
            "%s: after a store miss the areas %08x are not inline's %08x", caches[c][0], g_hash[RUN_MISSING],
            g_hash[RUN_INLINE]);
        CHECK(!g_have[RUN_NO_WORKER] || !g_have[RUN_INLINE] || g_hash[RUN_NO_WORKER] == g_hash[RUN_INLINE],
            "%s: with no worker the areas %08x are not inline's %08x", caches[c][0], g_hash[RUN_NO_WORKER],
            g_hash[RUN_INLINE]);
    }
    if( g_failures )
    {
        printf("worldmap_load_split_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("worldmap_load_split_test: OK\n");
    return 0;
}
