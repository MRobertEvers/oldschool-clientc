/*
 * A rebuild's REGION: what the window is, put on the shelf for the sealed tasks
 * that make it (coop/kinds/coop_world.h); the task that has the region made,
 * wherever there is room, and reads it into a world of the job's, a piece at a
 * time, for the commit to swap in (app_world_job.c).
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "coop/kinds/coop_world.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_rebuild_job.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "world/world.h"

/* Elements given their places a unit. */
#define APP_WORLD_PLACES_PER_UNIT 512

/* ---- the window ----------------------------------------------------------- */

struct CacheLibraryCache
app_world_region_cache(struct App const* app)
{
    struct RSCache_Dat2Disk const* const disk = CacheMounts_Dat2Disk(&app->cache_mounts);
    struct CacheLibraryCache cache = { .profile = TaskWorker_WireProfile_Of(
                                           CacheProvider_Profile(app->provider)) };

    if( disk && disk->directory )
        snprintf(cache.dir, sizeof(cache.dir), "%s", disk->directory);
    return cache;
}

static void
window_varps(
    struct CoopParcel* parcel,
    struct CoopWorldWindow const* head,
    struct VarPManager const* varps)
{
    struct CoopWorldVarbit* const varbits =
        COOP_PARCEL_AT(parcel, head->varbits, struct CoopWorldVarbit);

    for( int i = 0; i < varps->varp_count; i++ )
        COOP_PARCEL_AT(parcel, head->varps, int32_t)[i] = varps->var[i];
    if( varps->varp_high_count > 0 )
        CoopParcel_Write(
            parcel,
            head->varp_high,
            varps->varp_high_ids,
            (size_t)varps->varp_high_count * sizeof(int32_t));
    for( int i = 0; i < varps->varbit_count; i++ )
        varbits[i] = (struct CoopWorldVarbit){
            varps->varbit_types[i].basevar,
            varps->varbit_types[i].startbit,
            varps->varbit_types[i].endbit,
        };
}

/* The job's window as its sealed tasks are told it. */
static struct CoopParcel*
window_parcel(struct App* app)
{
    struct WorldRebuildJob const* const job = &app->world_job;
    struct VarPManager const* const varps = &job->stage_varps;
    int const level = app_cinema_level(app);
    struct CoopWorldWindow head = { .kind = job->have_zones    ? WORLD_BUILD_INSTANCE
                                            : job->zone_x >= 0 ? WORLD_BUILD_CENTERZONE
                                                               : WORLD_BUILD_CHUNKLIST,
                                    .lowmem = app->lowmem,
                                    .lowmem_level = level < 0 ? 0
                                                    : level >= WORLD_MAP_TERRAIN_LEVELS
                                                        ? WORLD_MAP_TERRAIN_LEVELS - 1
                                                        : level,
                                    .loc_occluders_off = app->features.loc_occluders_off,
                                    .ground_decor_blocks_inactive =
                                        app->features.ground_decor_blocks_inactive,
                                    .varp_count = varps->varp_count,
                                    .varp_direct_count = varps->varp_direct_count,
                                    .varp_high_count = varps->varp_high_count,
                                    .varbit_count = varps->varbit_count };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(head));
    struct CoopParcel* parcel;

    assert(job->stage_varps_taken);
    assert(job->chunk_count <= CACHE_LIBRARY_SQUARES_MAX);
    head.need = (struct CacheLibraryNeed){ .cache = app_world_region_cache(app),
                                           .what = CACHE_LIBRARY_WINDOW,
                                           .zone_x = job->zone_x,
                                           .zone_z = job->zone_z,
                                           .scene_size = app->revconfig_profile.memory.working_map,
                                           .square_count = job->chunk_count,
                                           .instance = job->have_zones };
    for( int i = 0; i < job->chunk_count * 2; i++ )
        head.need.squares[i] = job->chunks[i];
    _Static_assert(sizeof(head.need.templates) == sizeof(job->zones), "the grid travels whole");
    if( job->have_zones )
        memcpy(head.need.templates, job->zones, sizeof(job->zones));
    _Static_assert(sizeof(head.readbit) == sizeof(varps->readbit), "the masks travel whole");
    memcpy(head.readbit, varps->readbit, sizeof(head.readbit));
    head.varps = CoopLayout_Add(&layout, (size_t)varps->varp_count * sizeof(int32_t));
    head.varp_high = CoopLayout_Add(&layout, (size_t)varps->varp_high_count * sizeof(int32_t));
    head.varbits =
        CoopLayout_Add(&layout, (size_t)varps->varbit_count * sizeof(struct CoopWorldVarbit));
    parcel = CoopParcel_New(&layout);
    CoopParcel_Write(parcel, at, &head, sizeof(head));
    window_varps(parcel, &head, varps);
    return parcel;
}

/* ---- read ----------------------------------------------------------------- */

static struct CoopWorldRegionOut const*
region_head(struct AppWorldRegion const* region)
{
    return COOP_PARCEL_READ_ROOT(region->part, struct CoopWorldRegionOut);
}

/* The job's world, and where its elements go. */
static void
region_open(struct App* app)
{
    struct WorldRebuildJob* const job = &app->world_job;
    struct AppWorldRegion* const region = &app->world_region;

    job->stage_world = World_New();
    job->stage_builder =
        WorldBuilder_New(job->stage_world, app->provider, app->scene, &job->stage_varps);
    App_WorldBuildPrepare(app, job->stage_builder);
    WorldBuilder_SetSceneView(job->stage_builder, app_world_job_stage_view(app));
    ToriDraw_SceneSetDeferredPool(app->scene, job->stage_builder->static_pool);
    WorldRegionReader_Begin(
        &region->reader,
        job->stage_builder,
        COOP_PARCEL_READ_AT(region->part, region_head(region)->bytes, void),
        (size_t)region_head(region)->size);
}

static void
region_close(struct AppWorldRegion* region)
{
    CoopParcel_Free(region->part);
    region->part = NULL;
}

void
app_world_region_read_now(struct App* app)
{
    struct AppWorldRegion* const region = &app->world_region;

    assert(app);
    assert(region->part);
    region_open(app);
    while( WorldRegionReader_Next(&region->reader) != WORLD_REGION_READ_DONE )
        WorldRegionReader_Step(&region->reader, INT32_MAX);
    region_close(region);
}

/* No room for the elements of a second window beside the first's, and what the
 * game makes meanwhile. The largest seen takes 31,372 of the scene's 131,072
 * ids. TORIRS_WORLD_JOB_ID_SPARE: another number for what is left free, to run
 * out. */
static int
region_crowded(struct App const* app)
{
    static int spare = -1;

    if( spare < 0 )
    {
        char const* const value = getenv("TORIRS_WORLD_JOB_ID_SPARE");

        spare = value && value[0] ? (int)strtol(value, NULL, 0) : 4096;
    }
    return ToriDraw_SceneElementLiveCount(app->scene) + region_head(&app->world_region)->elements +
               spare >
           TORIDRAW_SCENE_MAX_ELEMENTS;
}

/* ---- the task ------------------------------------------------------------- */

struct Task_WorldRegion
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    struct CoopJob job;
    int pending;
};

/* What the region says of itself, for the commit's lines. */
static void
region_report(struct App* app)
{
    struct WorldRebuildJob* const job = &app->world_job;
    struct CoopWorldRegionOut const* const head = region_head(&app->world_region);

    job->build_units = head->units;
    job->report.chunk_count = job->chunk_count;
    job->report.locs = head->loc_count;
    job->report.models = head->models;
    job->report.resumes = head->rounds;
    job->report.t_assets_ms = WorldBuilder_TimingNowMs();
    job->report.done = 1;
    if( head->failed > 0 )
        TORIRS_LOG(
            "world_job: zone %d,%d: %d record(s) could not be read; made without them\n",
            job->zone_x,
            job->zone_z,
            head->failed);
}

static void
region_start(struct Task_WorldRegion* self)
{
    struct CoopWorldRegionIn const in = { self->app->world_region.window };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(in));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, &in, sizeof(in));
    CoopJob_Start(self->app->coop, &self->task, &self->job, COOP_KIND_WORLD_REGION, 0, parcel);
}

static void
region_locs(struct Task_WorldRegion* self)
{
    struct AppWorldRegion const* const region = &self->app->world_region;
    int32_t const* const locs =
        COOP_PARCEL_READ_AT(region->part, region_head(region)->locs, int32_t);

    for( int i = 0; i < region_head(region)->loc_count; i++ )
        (void)Assets_Await(
            self->app->provider->assets,
            AssetKey_Make(ASSET_KIND_CONFIG, locs[i], ASSET_CONFIG_LOC),
            &self->pending);
}

static int
Task_WorldRegion_Run(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct Task_WorldRegion* const self = (struct Task_WorldRegion*)task;
    struct App* const app = self->app;
    struct AppWorldRegion* const region = &app->world_region;

    PT_BEGIN(&self->pt);
    app->world_job.report.t_start_ms = WorldBuilder_TimingNowMs();
    region_start(self);
    COOP_AWAIT_PART(&self->pt, &self->job);
    region->part = CoopJob_TakePart(&self->job);
    /* Whatever the window, there is a region of it. */
    assert(region->part);
    WorldRebuildJob_StageBegin(&app->world_job);
    region_report(app);
    /* The game's own of what stands in it: their menus, their sounds. */
    region_locs(self);
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    if( region_crowded(app) )
        app->world_job.in_place = 1;
    /* The old picture goes first: read at the commit. */
    if( app->world_job.in_place )
        PT_EXIT(&self->pt);
    region_open(app);
    while( WorldRegionReader_Next(&region->reader) == WORLD_REGION_READ_PLACES )
    {
        PT_TASK_YIELD_BEFORE(LEDGER_PART, APP_WORLD_PLACES_PER_UNIT);
        WorldRegionReader_Step(&region->reader, APP_WORLD_PLACES_PER_UNIT);
    }
    while( WorldRegionReader_Next(&region->reader) != WORLD_REGION_READ_DONE )
    {
        PT_TASK_YIELD_BEFORE(LEDGER_SCENE, (uint32_t)(region_head(region)->size >> 10) + 1u);
        WorldRegionReader_Step(&region->reader, 0);
    }
    region_close(region);
    PT_END(&self->pt);
}

static void
Task_WorldRegion_Free(struct ToriRS_Task* task)
{
    struct Task_WorldRegion* const self = (struct Task_WorldRegion*)task;

    if( self->pending > 0 )
        Assets_Unjoin(self->app->provider->assets, &self->pending);
    CoopJob_End(&self->job);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable k_region_vtable = {
    .run = Task_WorldRegion_Run,
    .free = Task_WorldRegion_Free,
};

struct ToriRS_Task*
app_world_region_task(struct App* app)
{
    struct AppWorldRegion* const region = &app->world_region;
    struct Task_WorldRegion* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(app);
    assert(self);
    assert(!region->window);
    self->task.vtable = &k_region_vtable;
    strcpy(self->task.name, "WorldRegion");
    self->app = app;
    PT_INIT(&self->pt);
    region->window = COOP_KEY_SHELF | ++region->windows;
    CoopBridge_Shelve(app->coop, region->window, window_parcel(app));
    return &self->task;
}

void
app_world_region_drop(struct App* app)
{
    struct AppWorldRegion* const region = &app->world_region;

    assert(app);
    region_close(region);
    WorldRegionReader_End(&region->reader);
    if( region->window )
        CoopBridge_Unshelve(app->coop, region->window);
    region->window = 0;
}
