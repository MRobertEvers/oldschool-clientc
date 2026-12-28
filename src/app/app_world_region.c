/*
 * THE REGIONS: everything the game reads of a window -- heights, collision, what
 * stands where -- made by a sealed task (coop/kinds/coop_world.h), read into a
 * World beside the one in use, and made the world. A region is there for as long
 * as a zone is made of it or its World is the one in use, so there may be a few;
 * what is done of which, and when, is the world stream's to say
 * (app_world_stream.c), and each step here is one of its commands.
 *
 * READING it (LAND) is all that follows the size of the window: the bytes, the
 * stand-ins for what is on the screen, the tile index, the triggers, the map
 * image. The commit after it swaps pointers.
 *
 * ZONES. Reading gives each place of the window a zone of the scene
 * (toridraw_scene_zones.h): its own, of places alone, or one the last window has
 * and the new one takes as it is. `made` says which are this region's to free if
 * no version of them is ever begun.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "app/app_world_region.h"
#include "coop/kinds/coop_world.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_rebuild_job.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"
#include "world/world.h"

#define REGIONS_MAX (int)(sizeof(((struct AppWorldRegions*)0)->rows) / sizeof(void*))

/* ---- the list ------------------------------------------------------------- */

struct AppWorldRegion*
app_world_region_named(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldRegions* const all = &app->world_regions;

    assert(id != WORLD_STREAM_NONE);
    for( int i = 0; i < REGIONS_MAX; i++ )
        if( all->rows[i] && all->rows[i]->id == id )
            return all->rows[i];
    assert(0 && "no such region");
    return NULL;
}

static struct AppWorldRegion*
region_new(
    struct App* app,
    WorldStreamId id,
    struct WorldStreamWindow window)
{
    struct AppWorldRegions* const all = &app->world_regions;
    int const places = window.side * window.side;

    for( int i = 0; i < REGIONS_MAX; i++ )
    {
        struct AppWorldRegion* region;

        if( all->rows[i] )
            continue;
        region = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*region));
        assert(region);
        all->rows[i] = region;
        region->id = id;
        region->at = window;
        region->carried = ToriMem_Calloc(ToriMem_Scene(), (size_t)places, sizeof(*region->carried));
        region->made = ToriMem_Calloc(ToriMem_Scene(), (size_t)places, 1);
        region->begun = ToriMem_Calloc(ToriMem_Scene(), (size_t)places, 1);
        assert(region->carried);
        assert(region->made);
        assert(region->begun);
        return region;
    }
    assert(0 && "more regions than the world stream has");
    return NULL;
}

int
app_world_region_place(
    struct AppWorldRegion const* region,
    int zone_x,
    int zone_z)
{
    int const x = zone_x - region->at.base_x;
    int const z = zone_z - region->at.base_z;

    if( x < 0 || z < 0 || x >= region->at.side || z >= region->at.side )
        return -1;
    return x + z * region->at.side;
}

/* ---- the window ----------------------------------------------------------- */

struct CacheLibraryCache
app_world_region_cache(struct App const* app)
{
    struct RSCache_Dat2Disk const* const disk = CacheMounts_Dat2Disk(&app->cache_mounts);
    struct CacheLibraryCache cache = { .profile = CoopProfile_Of(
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

/* The pending job's window as its sealed tasks are told it. */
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

uint64_t
app_world_region_window(
    struct App* app,
    struct AppWorldRegion* region)
{
    assert(region->ask);
    if( region->window == 0 )
    {
        region->window = COOP_KEY_SHELF | ++app->world_regions.windows;
        CoopBridge_Shelve(app->coop, region->window, CoopParcel_Copy(region->ask));
    }
    return region->window;
}

static void
region_unshelve(
    struct App* app,
    struct AppWorldRegion* region)
{
    if( region->window )
        CoopBridge_Unshelve(app->coop, region->window);
    region->window = 0;
}

void
app_world_region_made_whole(
    struct App* app,
    WorldStreamId id)
{
    region_unshelve(app, app_world_region_named(app, id));
}

/* ---- how much there is to read ---------------------------------------------- */

enum
{
    /* A unit of the rest costs about what a unit of the bytes does. */
    REGION_PAIR_UNITS = 6,   /* a place's stand-ins */
    REGION_LOCS_A_UNIT = 24, /* scenery asked for its trigger */
    REGION_MAP_UNITS = 6,    /* a column of tiles drawn on the map image */
    REGION_ICONS_UNITS = 32, /* what stands on it */
    REGION_SUM_UNITS = 1024, /* all of it summed */
};

/* The steps after the bytes, in order. */
enum RegionRest
{
    REGION_PAIRS = 0,
    REGION_TRIGGERS,
    REGION_MAP,
    REGION_ICONS,
    REGION_SUM,
    REGION_RESTS
};

static uint32_t
region_rest_units(
    struct AppWorldRegion const* region,
    enum RegionRest which)
{
    uint32_t const side = (uint32_t)region->at.side;

    if( which == REGION_PAIRS )
        return side * side * REGION_PAIR_UNITS;
    if( which == REGION_TRIGGERS )
        return (uint32_t)region->reader.element_count / REGION_LOCS_A_UNIT + 1u;
    if( which == REGION_MAP )
        return (uint32_t)region->reader.scene_size * REGION_MAP_UNITS;
    if( which == REGION_ICONS )
        return REGION_ICONS_UNITS;
    assert(which == REGION_SUM);
    return TORI_TELEM_ON(WORLD_SWAP) ? REGION_SUM_UNITS : 0u;
}

static uint32_t
region_rests_units(struct AppWorldRegion const* region)
{
    uint32_t units = 0;

    for( int i = 0; i < REGION_RESTS; i++ )
        units += region_rest_units(region, (enum RegionRest)i);
    return units;
}

/* ---- made ----------------------------------------------------------------- */

struct Task_WorldRegion
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    WorldStreamId id;
    struct CoopJob job;
    int pending;
};

static struct CoopWorldRegionOut const*
region_head(struct AppWorldRegion const* region)
{
    return COOP_PARCEL_READ_ROOT(region->part, struct CoopWorldRegionOut);
}

/* What the region says of itself, for the commit's lines. */
static void
region_report(
    struct App* app,
    struct AppWorldRegion const* region)
{
    struct WorldRebuildJob* const job = &app->world_job;
    struct CoopWorldRegionOut const* const head = region_head(region);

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
    struct CoopWorldRegionIn const in = { app_world_region_window(
        self->app, app_world_region_named(self->app, self->id)) };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(in));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, &in, sizeof(in));
    CoopJob_Start(self->app->coop, &self->task, &self->job, COOP_KIND_WORLD_REGION, 0, parcel);
}

static void
region_locs(struct Task_WorldRegion* self)
{
    struct AppWorldRegion const* const region = app_world_region_named(self->app, self->id);
    int32_t const* const locs =
        COOP_PARCEL_READ_AT(region->part, region_head(region)->locs, int32_t);

    for( int i = 0; i < region_head(region)->loc_count; i++ )
        (void)Assets_Await(
            self->app->provider->assets,
            AssetKey_Make(ASSET_KIND_CONFIG, locs[i], ASSET_CONFIG_LOC),
            &self->pending);
}

/* It has come, and is looked over: how much there is to read, and what of the
 * window before it is the same. */
static void
region_made(struct Task_WorldRegion* self)
{
    struct App* const app = self->app;
    struct AppWorldRegion* const region = app_world_region_named(app, self->id);
    struct CoopWorldRegionOut const* const head = region_head(region);
    int const places = region->at.side * region->at.side;
    uint8_t* const same = ToriMem_Calloc(ToriMem_Scene(), (size_t)places, 1);

    assert(same);
    region->task = NULL;
    WorldRegionReader_Begin(
        &region->reader, COOP_PARCEL_READ_AT(region->part, head->bytes, void), (size_t)head->size);
    assert(region->reader.side == region->at.side);
    app_world_stream_same(app, region, same);
    if( app_world_alone(app) )
        CacheProvider_TrimBuildInputs(app->provider);
    region->read_units = WorldRegionReader_Units(&region->reader);
    region->units = region->read_units + region_rests_units(region);
    WorldStream_RegionMade(app->world_stream.module, region->id, region->units, same);
    ToriMem_Free(ToriMem_Scene(), same);
}

static enum ToriRS_TaskStep
Task_WorldRegion_Step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct Task_WorldRegion* const self = (struct Task_WorldRegion*)task;
    struct App* const app = self->app;

    (void)io;
    PT_BEGIN(&self->pt);
    app->world_job.report.t_start_ms = WorldBuilder_TimingNowMs();
    region_start(self);
    COOP_AWAIT_PART(&self->pt, &self->job);
    app_world_region_named(app, self->id)->part = CoopJob_TakePart(&self->job);
    /* Whatever the window, there is a region of it. */
    assert(app_world_region_named(app, self->id)->part);
    region_report(app, app_world_region_named(app, self->id));
    /* The game's own of what stands in it: their menus, their sounds. */
    region_locs(self);
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    region_made(self);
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
    .step = Task_WorldRegion_Step,
    .free = Task_WorldRegion_Free,
};

void
app_world_region_make(
    struct App* app,
    WorldStreamId id,
    struct WorldStreamWindow window)
{
    struct AppWorldRegion* const region = region_new(app, id, window);
    struct Task_WorldRegion* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    assert(app->world_job.stage_varps_taken);
    self->task.vtable = &k_region_vtable;
    strcpy(self->task.name, "WorldRegion");
    self->app = app;
    self->id = id;
    PT_INIT(&self->pt);
    region->ask = window_parcel(app);
    region->task = &self->task;
    ToriRS_TaskQueue_Add(app->background_runner.queue, region->task);
}

void
app_world_region_built(
    struct App* app,
    WorldStreamId id,
    struct WorldStreamWindow window)
{
    struct AppWorldRegion* const region = region_new(app, id, window);

    /* Its zones are the scene's already. */
    WorldStream_RegionMade(app->world_stream.module, region->id, 0, NULL);
}

/* ---- read ----------------------------------------------------------------- */

/* A World and a builder of its own, and which places are carried. */
static void
region_open(
    struct App* app,
    struct AppWorldRegion* region)
{
    int const side = region->at.side;

    region->world = World_New();
    region->builder =
        WorldBuilder_New(region->world, app->provider, app->scene, &app->world_job.stage_varps);
    App_WorldBuildPrepare(app, region->builder);
    for( int i = 0; i < side * side; i++ )
    {
        region->carried[i] = app_world_stream_carried(
            app, region->at.base_x + i % side, region->at.base_z + i / side);
        region->made[i] = region->carried[i] == TORIDRAW_ZONE_ID_NONE;
    }
}

/* What is drawn at a place now stands in for what is to come there. */
static void
region_pair(
    struct App* app,
    struct AppWorldRegion* region,
    int place)
{
    ToriDraw_ZoneId const drawn = app_world_stream_drawn(
        app,
        region->at.base_x + place % region->at.side,
        region->at.base_z + place / region->at.side);

    if( region->made[place] && drawn != TORIDRAW_ZONE_ID_NONE )
        ToriDraw_SceneZonePair(app->scene, region->reader.zones[place], drawn);
}

/* Units [from, to) of the step `which`. */
static void
region_rest(
    struct App* app,
    struct AppWorldRegion* region,
    enum RegionRest which,
    uint32_t from,
    uint32_t to)
{
    if( which == REGION_PAIRS )
        /* A place with its last unit. */
        for( uint32_t i = from / REGION_PAIR_UNITS; i < to / REGION_PAIR_UNITS; i++ )
            region_pair(app, region, (int)i);
    else if( which == REGION_TRIGGERS )
        App_ClientTriggersPrepare(
            app, region->world, region->id, (int)(to - from) * REGION_LOCS_A_UNIT);
    else if( which == REGION_MAP )
        App_WorldMapPrebakeColumns(
            app, region->world, (int)(from / REGION_MAP_UNITS), (int)(to / REGION_MAP_UNITS));
    else if( which == REGION_ICONS && from == 0 )
        App_WorldMapPrebakeIcons(app, region->world);
    else if( which == REGION_SUM && from == 0 )
        app_world_job_scene_sum(region->world, &region->sum);
}

void
app_world_region_land(
    struct App* app,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount)
{
    struct AppWorldRegion* const region = app_world_region_named(app, id);
    uint32_t const to = from + amount;
    uint32_t start = region->read_units;

    if( from == 0 )
        region_open(app, region);
    if( from < region->read_units )
        WorldRegionReader_Read(
            &region->reader,
            region->builder,
            region->carried,
            (to < region->read_units ? to : region->read_units) - from);
    for( int i = 0; i < REGION_RESTS; i++ )
    {
        uint32_t const units = region_rest_units(region, (enum RegionRest)i);
        uint32_t const a = from > start ? from - start : 0u;
        uint32_t const b = to > start ? (to - start < units ? to - start : units) : 0u;

        if( a < b )
            region_rest(app, region, (enum RegionRest)i, a, b);
        start += units;
    }
    if( to < region->units )
        return;
    /* What is kept of it is which element is which. */
    CoopParcel_Free(region->part);
    region->part = NULL;
}

/* ---- in use --------------------------------------------------------------- */

void
app_world_region_commit(
    struct App* app,
    WorldStreamId id,
    WorldStreamId before)
{
    struct AppWorldRegion* const region = app_world_region_named(app, id);

    WorldBuilder_RegionSwap(
        WorldviewRegistry_Get(&app->worldviews, WORLDVIEW_ROOT)->builder, region->builder);
    /* The World it was read into has the old scene now, which goes with the region
     * that was in use; with none, there was no scene. */
    WorldBuilder_Free(region->builder);
    region->builder = NULL;
    if( before == WORLD_STREAM_NONE )
        World_Free(region->world);
    else
    {
        struct AppWorldRegion* const old = app_world_region_named(app, before);

        assert(!old->world);
        old->world = region->world;
    }
    region->world = NULL;
}

void
app_world_region_leave(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(app, id);
    struct WorldBuilder* const live = WorldviewRegistry_Get(&app->worldviews, WORLDVIEW_ROOT)->builder;
    struct WorldBuilder* empty;

    assert(!region->world);
    region->world = World_New();
    empty = WorldBuilder_New(region->world, app->provider, app->scene, &app->varps);
    WorldBuilder_RegionLeave(live, empty);
    WorldBuilder_Free(empty);
}

struct World const*
app_world_region_read(
    struct App const* app,
    WorldStreamId id)
{
    for( int i = 0; i < REGIONS_MAX; i++ )
    {
        struct AppWorldRegion const* const region = app->world_regions.rows[i];

        if( region && region->id == id && region->world && !region->part )
            return region->world;
    }
    return NULL;
}

/* ---- let go --------------------------------------------------------------- */

void
app_world_region_cancel(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(app, id);

    /* What makes it stops at its next unit. */
    if( region->task )
        ToriRS_TaskQueue_Remove(app->background_runner.queue, region->task);
    region->task = NULL;
    app_world_region_free(app, id, 0, 1, 1);
}

/* A zone of its places that no version was ever begun of: another region's, if it
 * has it, or gone. */
static void
region_free_place(
    struct App* app,
    struct AppWorldRegion* region,
    int place)
{
    ToriDraw_ZoneId const zone = region->reader.zones ? region->reader.zones[place] : 0u;

    if( zone == TORIDRAW_ZONE_ID_NONE || !region->made[place] || region->begun[place] ||
        !ToriDraw_SceneZoneIsLive(app->scene, zone) )
        return;
    for( int i = 0; i < REGIONS_MAX; i++ )
    {
        struct AppWorldRegion* const other = app->world_regions.rows[i];
        int at;

        if( !other || other == region || !other->made )
            continue;
        at = app_world_region_place(
            other,
            region->at.base_x + place % region->at.side,
            region->at.base_z + place / region->at.side);
        if( at < 0 || other->reader.zones[at] != zone )
            continue;
        other->made[at] = 1;
        return;
    }
    (void)ToriDraw_SceneZoneFree(app->scene, zone, INT32_MAX);
}

/* The elements of what the server put into the World `region` has, which are in no
 * zone: scenery slots [from, to). */
static void
region_free_loose(
    struct App* app,
    struct World* world,
    int from,
    int to)
{
    struct World_EntityPool* const pool = &world->entities.scenery;

    for( int i = from; i < to && i < pool->count; i++ )
    {
        struct WorldEntity_Scenery const* sc;

        if( !World_EntityPoolIsActive(pool, i) )
            continue;
        sc = World_EntityPoolAt(pool, i);
        if( sc->runtime_spawn && sc->element_id >= 0 &&
            ToriDraw_SceneElementZone(app->scene, sc->element_id) == TORIDRAW_ZONE_ID_NONE )
            ToriDraw_SceneElementRemove(app->scene, sc->element_id);
    }
}

static void
region_forget(
    struct App* app,
    struct AppWorldRegion* region)
{
    for( int i = 0; i < REGIONS_MAX; i++ )
        if( app->world_regions.rows[i] == region )
            app->world_regions.rows[i] = NULL;
    WorldRegionReader_End(&region->reader);
    ToriMem_Free(ToriMem_Scene(), region);
}

static void
region_free_rest(
    struct App* app,
    struct AppWorldRegion* region)
{
    /* It was in use: once a rebuild, after it. */
    if( region->world )
        WorldBuilder_ReconcileElements(
            WorldviewRegistry_Get(&app->worldviews, WORLDVIEW_ROOT)->builder);
    WorldBuilder_Free(region->builder);
    World_Free(region->world);
    CoopParcel_Free(region->part);
    region_unshelve(app, region);
    CoopParcel_Free(region->ask);
    region->ask = NULL;
    ToriMem_Free(ToriMem_Scene(), region->carried);
    ToriMem_Free(ToriMem_Scene(), region->made);
    ToriMem_Free(ToriMem_Scene(), region->begun);
    region->builder = NULL;
    region->world = NULL;
    region->part = NULL;
    region->carried = NULL;
    region->made = NULL;
    region->begun = NULL;
    region->gone = true;
    if( region->readers == 0 )
        region_forget(app, region);
}

void
app_world_region_read_by(
    struct App* app,
    WorldStreamId id,
    int place)
{
    struct AppWorldRegion* const region = app_world_region_named(app, id);

    region->begun[place] = 1;
    region->readers++;
}

void
app_world_region_read_done(
    struct App* app,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(app, id);

    assert(region->readers > 0);
    region->readers--;
    if( region->gone && region->readers == 0 )
        region_forget(app, region);
}

/* `at` of `total` parts of `count` things. */
static int
region_share(
    int count,
    uint32_t at,
    uint32_t total)
{
    return (int)((uint64_t)count * at / total);
}

void
app_world_region_free(
    struct App* app,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount,
    uint32_t total)
{
    struct AppWorldRegion* const region = app_world_region_named(app, id);
    int const places = region->at.side * region->at.side;
    uint32_t const to = from + amount;

    for( int i = region_share(places, from, total); i < region_share(places, to, total); i++ )
        region_free_place(app, region, i);
    if( region->world )
    {
        int const slots = region->world->entities.scenery.count;

        region_free_loose(
            app, region->world, region_share(slots, from, total), region_share(slots, to, total));
    }
    if( to == total )
        region_free_rest(app, region);
}
