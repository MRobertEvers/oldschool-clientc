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
#include "app/app_world_stream.h"
#include "coop/kinds/coop_world.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "telemetry/telemetry.h"
#include "world/world.h"

/* ---- the list ------------------------------------------------------------- */

struct AppWorldRegion*
app_world_region_named(
    struct AppWorldStream* s,
    WorldStreamId id)
{

    assert(id != WORLD_STREAM_NONE);
    for( int i = 0; i < APP_WORLD_REGIONS_MAX; i++ )
        if( s->regions[i] && s->regions[i]->id == id )
            return s->regions[i];
    assert(0 && "no such region");
    return NULL;
}

static struct AppWorldRegion*
region_alloc(
    WorldStreamId id,
    struct WorldStreamWindow window)
{
    size_t const places = (size_t)window.side * (size_t)window.side;
    struct AppWorldRegion* const region = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*region));

    assert(region);
    region->id = id;
    region->at = window;
    region->carried = ToriMem_Calloc(ToriMem_Scene(), places, sizeof(*region->carried));
    region->made = ToriMem_Calloc(ToriMem_Scene(), places, 1);
    region->begun = ToriMem_Calloc(ToriMem_Scene(), places, 1);
    region->owns = ToriMem_Calloc(ToriMem_Scene(), places, 1);
    assert(region->carried);
    assert(region->made);
    assert(region->begun);
    assert(region->owns);
    return region;
}

static struct AppWorldRegion*
region_new(
    struct AppWorldStream* s,
    WorldStreamId id,
    struct WorldStreamWindow window)
{
    for( int i = 0; i < APP_WORLD_REGIONS_MAX; i++ )
        if( !s->regions[i] )
        {
            s->regions[i] = region_alloc(id, window);
            ZoneOwners_Add(&s->owners, s->regions[i], window, s->regions[i]->owns);
            return s->regions[i];
        }
    assert(0 && "more regions than the world stream has");
    return NULL;
}

struct WorldMapAhead*
app_world_region_map_ahead(struct App const* app)
{
    struct AppWorldStream* const s = app_world_stream_of(app, WORLDVIEW_ROOT);

    return s && s->region != WORLD_STREAM_NONE ? &app_world_region_named(s, s->region)->map : NULL;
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

/* ---- an edit's ------------------------------------------------------------ */

/* The one that is made for it. */
static struct AppWorldRegion*
region_maker(struct AppWorldRegion* region)
{
    return region->patch ? region->patch : region;
}

/* Place `place` in the window of its patch; -1: it is none of the touched zones. */
static int
region_touched(
    struct AppWorldRegion const* region,
    int place)
{
    int in;

    if( !region->patch )
        return -1;
    in = app_world_region_place(
        region->patch,
        region->at.base_x + place % region->at.side,
        region->at.base_z + place / region->at.side);
    return in >= 0 && region->plan->zones[in] ? in : -1;
}

struct AppWorldRegion*
app_world_region_source(
    struct AppWorldRegion* region,
    int place,
    int* place_in)
{
    int const in = region_touched(region, place);

    *place_in = in < 0 ? place : in;
    return in < 0 ? region : region->patch;
}

ToriDraw_ZoneId
app_world_region_zone(
    struct AppWorldRegion* region,
    int place)
{
    struct AppWorldRegion const* const source = app_world_region_source(region, place, &place);

    return source->reader.zones ? source->reader.zones[place] : TORIDRAW_ZONE_ID_NONE;
}

uint32_t
app_world_region_zone_at(
    void* region,
    int place)
{
    return app_world_region_zone(region, place);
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

uint64_t
app_world_region_window(
    struct AppWorldStream* s,
    struct AppWorldRegion* region)
{
    if( region->window == 0 )
    {
        struct CacheLibraryCache const cache = app_world_region_cache(s->app);

        region->window = COOP_KEY_SHELF | ++s->app->world_streams.windows;
        CoopBridge_Shelve(s->app->coop, region->window, WorldAsk_Parcel(&region->ask, &cache));
    }
    return region->window;
}

static void
region_unshelve(
    struct AppWorldStream* s,
    struct AppWorldRegion* region)
{
    if( region->window )
        CoopBridge_Unshelve(s->app->coop, region->window);
    region->window = 0;
}

void
app_world_region_made_whole(
    struct AppWorldStream* s,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);

    region_unshelve(s, region);
    if( region->patch )
        region_unshelve(s, region->patch);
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
    struct AppWorldStream const* s,
    struct AppWorldRegion const* region,
    enum RegionRest which)
{
    uint32_t const side = (uint32_t)region->at.side;

    if( which == REGION_PAIRS )
        return side * side * REGION_PAIR_UNITS;
    /* The map image is the root scene's, and a deck's few locs are asked for their
     * triggers when it is there. An edit changes a few tiles of the image and fires
     * nothing. */
    if( s->view != WORLDVIEW_ROOT || region->id == WORLD_STREAM_NONE )
        return 0;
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
region_rests_units(
    struct AppWorldStream const* s,
    struct AppWorldRegion const* region)
{
    uint32_t units = 0;

    for( int i = 0; i < REGION_RESTS; i++ )
        units += region_rest_units(s, region, (enum RegionRest)i);
    return units;
}

/* ---- made ----------------------------------------------------------------- */

/* Loc types asked for at a time: up to half a millisecond of loads. */
#define REGION_LOCS_AT_ONCE 16

struct Task_WorldRegion
{
    struct ToriRS_Task task;
    struct pt pt;
    struct AppWorldStream* s;
    struct AppWorldRegion* region;
    struct CoopJob job;
    int pending;
    int next_loc;
};

static struct CoopWorldRegionOut const*
region_head(struct AppWorldRegion const* region)
{
    return COOP_PARCEL_READ_ROOT(region->part, struct CoopWorldRegionOut);
}

/* What the region says of itself, for the commit's lines. */
static void
region_report(struct AppWorldRegion* region)
{
    struct CoopWorldRegionOut const* const head = region_head(region);

    region->t_made_ms = WorldBuilder_TimingNowMs();
    region->build_units = head->units;
    region->rounds = head->rounds;
    region->locs = head->loc_count;
    region->models = head->models;
    if( head->failed > 0 )
        TORIRS_LOG(
            "world: window at zone %d,%d: %d record(s) could not be read; made without them\n",
            region->at.base_x,
            region->at.base_z,
            head->failed);
}

static void
region_start(struct Task_WorldRegion* self)
{
    struct CoopWorldRegionIn const in = {
        app_world_region_window(self->s, region_maker(self->region)) };
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, sizeof(in));
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    self->region->t_make_ms = WorldBuilder_TimingNowMs();
    CoopParcel_Write(parcel, at, &in, sizeof(in));
    CoopJob_Start(self->s->app->coop, &self->task, &self->job, COOP_KIND_WORLD_REGION, 0, parcel);
}

/* The next few of the locs that are not here asked for; false once all of them
 * are. Their loads run on the parallel queue, which asks the ledger for nothing:
 * a whole window's in one go was 3-6 ms of one frame. */
static bool
region_locs(struct Task_WorldRegion* self)
{
    struct AppWorldRegion const* const region = region_maker(self->region);
    int32_t const* const locs =
        COOP_PARCEL_READ_AT(region->part, region_head(region)->locs, int32_t);

    while( self->next_loc < region_head(region)->loc_count && self->pending < REGION_LOCS_AT_ONCE )
        (void)Assets_Await(
            self->s->app->provider->assets,
            AssetKey_Make(ASSET_KIND_CONFIG, locs[self->next_loc++], ASSET_CONFIG_LOC),
            &self->pending);
    return self->pending > 0;
}

/* What the world stream is told of the window (tools/worldstream_areas.py). */
static void
region_area_line(
    struct AppWorldStream const* s,
    struct AppWorldRegion const* region,
    uint8_t const* same)
{
    int const places = region->at.side * region->at.side;
    char marks[WORLD_STREAM_SIDE_MAX * WORLD_STREAM_SIDE_MAX + 1];

    if( !TORI_TELEM_ON(WORLD_AREAS) )
        return;
    for( int i = 0; i < places; i++ )
        marks[i] = same[i] ? '1' : '0';
    marks[places] = '\0';
    TORI_TELEM_LINE(
        WORLD_AREAS,
        "world_areas: window view=%d region=%u at=%d,%d/%d units=%u edit=%d same=%s\n",
        s->view,
        region->id,
        region->at.base_x,
        region->at.base_z,
        region->at.side,
        region->units,
        region->patch != NULL,
        marks);
}

/* It has come, and is looked over: how much there is to read, and what of the
 * window before it is the same. */
static void
region_made(
    struct AppWorldStream* s,
    struct AppWorldRegion* region)
{
    struct AppWorldRegion* const maker = region_maker(region);
    struct CoopWorldRegionOut const* const head = region_head(maker);
    int const places = region->at.side * region->at.side;
    uint8_t* const same = ToriMem_Calloc(ToriMem_Scene(), (size_t)places, 1);

    assert(same);
    region->task = NULL;
    WorldRegionReader_Begin(
        &maker->reader, COOP_PARCEL_READ_AT(maker->part, head->bytes, void), (size_t)head->size);
    assert(maker->reader.side == maker->at.side);
    if( region->patch )
        for( int i = 0; i < places; i++ )
            same[i] = region_touched(region, i) < 0;
    else
        app_world_stream_same(s, region, same);
    if( app_world_alone(s->app) )
        CacheProvider_TrimBuildInputs(s->app->provider);
    maker->read_units = WorldRegionReader_Units(&maker->reader);
    maker->units = maker->read_units + region_rests_units(s, maker);
    region->units = maker->units;
    region_area_line(s, region, same);
    WorldStream_RegionMade(s->module, region->id, region->units, same);
    ToriMem_Free(ToriMem_Scene(), same);
}

static enum ToriRS_TaskStep
Task_WorldRegion_Step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_WorldRegion* const self = (struct Task_WorldRegion*)task;

    PT_BEGIN(&self->pt);
    region_start(self);
    COOP_AWAIT_PART(&self->pt, &self->job);
    region_maker(self->region)->part = CoopJob_TakePart(&self->job);
    /* Whatever the window, there is a region of it. */
    assert(region_maker(self->region)->part);
    region_report(region_maker(self->region));
    /* The game's own of what stands in it: their menus, their sounds. */
    while( region_locs(self) )
    {
        TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
        TASK_YIELD_IF_SPENT(&self->task, &self->pt, pass);
    }
    region_made(self->s, self->region);
    PT_END(&self->pt);
}

static void
Task_WorldRegion_Free(struct ToriRS_Task* task)
{
    struct Task_WorldRegion* const self = (struct Task_WorldRegion*)task;

    if( self->pending > 0 )
        Assets_Unjoin(self->s->app->provider->assets, &self->pending);
    CoopJob_End(&self->job);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable k_region_vtable = {
    .step = Task_WorldRegion_Step,
    .free = Task_WorldRegion_Free,
};

void
app_world_region_make(
    struct AppWorldStream* s,
    WorldStreamId id,
    struct WorldStreamWindow window)
{
    struct AppWorldRegion* const region = region_new(s, id, window);
    struct Task_WorldRegion* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_region_vtable;
    strcpy(self->task.name, "WorldRegion");
    self->s = s;
    self->region = region;
    PT_INIT(&self->pt);
    if( s->plan )
    {
        region->plan = s->plan;
        region->patch = region_alloc(WORLD_STREAM_NONE, s->plan->at);
        s->plan = NULL;
    }
    WorldAsk_Move(&region_maker(region)->ask, &s->ask);
    region->task = &self->task;
    ToriRS_TaskQueue_Add(s->app->background_runner.queue, region->task);
}

/* ---- read ----------------------------------------------------------------- */

/* A World and a builder of its own, and which places are carried. `plan`: of a patch,
 * whose touched zones alone are for the scene. */
static void
region_open(
    struct AppWorldStream* s,
    struct AppWorldRegion* region,
    struct WorldPatchPlan const* plan)
{
    int const side = region->at.side;

    region->world = World_New();
    region->builder =
        WorldBuilder_New(region->world, s->app->provider, s->app->scene, &region->ask.varps);
    WorldBuilder_SetSceneView(region->builder, s->view);
    WorldAsk_Rules(&region->ask, region->builder);
    for( int i = 0; plan && i < side * side; i++ )
        region->made[i] = plan->zones[i];
    for( int i = 0; !plan && i < side * side; i++ )
    {
        region->carried[i] = app_world_stream_carried(
            s, region->at.base_x + i % side, region->at.base_z + i / side);
        region->made[i] = region->carried[i] == TORIDRAW_ZONE_ID_NONE;
    }
}

/* The zones that are its own, once it is known which are not. */
static void
region_own(
    struct AppWorldStream* s,
    struct AppWorldRegion* region)
{
    for( int i = 0; i < region->at.side * region->at.side; i++ )
        if( region->made[i] && !region->begun[i] )
            ZoneOwners_Own(&s->owners, region, i);
}

/* What is drawn at a place now stands in for what is to come there. */
static void
region_pair(
    struct AppWorldStream* s,
    struct AppWorldRegion* region,
    int place)
{
    ToriDraw_ZoneId const drawn = app_world_stream_drawn(
        s,
        region->at.base_x + place % region->at.side,
        region->at.base_z + place / region->at.side);

    if( region->made[place] && drawn != TORIDRAW_ZONE_ID_NONE )
        ToriDraw_SceneZonePair(s->app->scene, region->reader.zones[place], drawn);
}

/* Units [from, to) of the step `which`. */
static void
region_rest(
    struct AppWorldStream* s,
    struct AppWorldRegion* region,
    enum RegionRest which,
    uint32_t from,
    uint32_t to)
{
    if( which == REGION_PAIRS )
        /* A place with its last unit. */
        for( uint32_t i = from / REGION_PAIR_UNITS; i < to / REGION_PAIR_UNITS; i++ )
            region_pair(s, region, (int)i);
    else if( which == REGION_TRIGGERS )
        App_ClientTriggersPrepare(
            s->app, region->world, region->id, (int)(to - from) * REGION_LOCS_A_UNIT);
    else if( which == REGION_MAP )
        App_WorldMapAheadColumns(
            s->app, &region->map, region->world, (int)(from / REGION_MAP_UNITS), (int)(to / REGION_MAP_UNITS));
    else if( which == REGION_ICONS && from == 0 )
        App_WorldMapAheadIcons(s->app, &region->map, region->world);
    else if( which == REGION_SUM && from == 0 )
        app_world_job_scene_sum(region->world, &region->sum);
}

void
app_world_region_land(
    struct AppWorldStream* s,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount)
{
    struct AppWorldRegion* const named = app_world_region_named(s, id);
    struct AppWorldRegion* const region = region_maker(named);
    uint32_t const to = from + amount;
    uint32_t start = region->read_units;

    if( from == 0 )
    {
        region_open(s, region, named->plan);
        /* A patch has its own way (app_world_region_commit_patch). */
        if( region == named )
            region_own(s, region);
    }
    if( from < region->read_units )
        WorldRegionReader_Read(
            &region->reader,
            region->builder,
            region->carried,
            (to < region->read_units ? to : region->read_units) - from);
    for( int i = 0; i < REGION_RESTS; i++ )
    {
        uint32_t const units = region_rest_units(s, region, (enum RegionRest)i);
        uint32_t const a = from > start ? from - start : 0u;
        uint32_t const b = to > start ? (to - start < units ? to - start : units) : 0u;

        if( a < b )
            region_rest(s, region, (enum RegionRest)i, a, b);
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
    struct AppWorldStream* s,
    WorldStreamId id,
    WorldStreamId before)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);

    WorldBuilder_RegionSwap(
        app_world_stream_builder(s), region->builder);
    /* The World it was read into has the old scene now, which goes with the region
     * that was in use; with none, there was no scene. */
    WorldBuilder_Free(region->builder);
    region->builder = NULL;
    if( before == WORLD_STREAM_NONE )
        World_Free(region->world);
    else
    {
        struct AppWorldRegion* const old = app_world_region_named(s, before);

        assert(!old->world);
        old->world = region->world;
    }
    region->world = NULL;
}

/* What `old` has is `region`'s: it is the window in use, but for what was touched. */
static void
region_take_over(
    struct AppWorldStream* s,
    struct AppWorldRegion* region,
    struct AppWorldRegion* old)
{
    /* Nothing is still to be read of what goes over (app_world_stream_edit). */
    assert(old->readers == 0);
    WorldAsk_Move(&region->ask, &old->ask);
    region->window = old->window;
    region->reader = old->reader;
    old->window = 0;
    memset(&old->reader, 0, sizeof(old->reader));
    for( int i = 0; i < region->at.side * region->at.side; i++ )
    {
        int const in = region_touched(region, i);

        if( in >= 0 )
        {
            region->reader.zones[i] = region->patch->reader.zones[in];
            region->made[i] = 1;
            if( !region->begun[i] )
                ZoneOwners_Own(&s->owners, region, i);
            continue;
        }
        region->made[i] = old->made[i];
        region->begun[i] = old->begun[i];
        if( !old->owns[i] )
            continue;
        old->owns[i] = 0;
        ZoneOwners_Own(&s->owners, region, i);
    }
}

void
app_world_region_commit_patch(
    struct AppWorldStream* s,
    WorldStreamId id,
    WorldStreamId before)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);
    struct AppWorldRegion* const old = app_world_region_named(s, before);
    struct AppWorldRegion* const patch = region->patch;
    int const places = patch->at.side * patch->at.side;
    ToriDraw_ZoneId* const was =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)places, sizeof(*was));

    assert(was);
    for( int i = 0; i < places; i++ )
        was[i] = app_world_region_zone(
            old,
            app_world_region_place(
                old,
                patch->at.base_x + i % patch->at.side,
                patch->at.base_z + i / patch->at.side));
    WorldPatch_Apply(
        app_world_stream_builder(s), patch->builder, region->plan->zones, was, patch->reader.zones);
    ToriMem_Free(ToriMem_Scene(), was);
    /* The rest of it was there to be read, no more. */
    for( int i = 0; i < places; i++ )
        if( !region->plan->zones[i] && patch->reader.zones[i] != TORIDRAW_ZONE_ID_NONE )
        {
            (void)ToriDraw_SceneZoneFree(s->app->scene, patch->reader.zones[i], INT32_MAX);
            patch->reader.zones[i] = TORIDRAW_ZONE_ID_NONE;
        }
    WorldBuilder_Free(patch->builder);
    World_Free(patch->world);
    patch->builder = NULL;
    patch->world = NULL;
    region_take_over(s, region, old);
}

void
app_world_region_leave(
    struct AppWorldStream* s,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);
    struct WorldBuilder* const live = app_world_stream_builder(s);
    struct WorldBuilder* empty;

    assert(!region->world);
    region->world = World_New();
    empty = WorldBuilder_New(region->world, s->app->provider, s->app->scene, &s->app->varps);
    WorldBuilder_RegionLeave(live, empty);
    WorldBuilder_Free(empty);
}

struct World const*
app_world_region_read(
    struct AppWorldStream const* s,
    WorldStreamId id)
{
    for( int i = 0; i < APP_WORLD_REGIONS_MAX; i++ )
    {
        struct AppWorldRegion const* const region = s->regions[i];

        if( region && region->id == id && region->world && !region->part )
            return region->world;
    }
    return NULL;
}

/* ---- let go --------------------------------------------------------------- */

void
app_world_region_cancel(
    struct AppWorldStream* s,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);

    /* What makes it stops at its next unit. */
    if( region->task )
        ToriRS_TaskQueue_Remove(s->app->background_runner.queue, region->task);
    region->task = NULL;
    app_world_region_free(s, id, 0, 1, 1);
}

/* The elements of what the server put into the World `region` has, which are in no
 * zone: scenery slots [from, to). */
static void
region_free_loose(
    struct AppWorldStream* s,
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
            ToriDraw_SceneElementZone(s->app->scene, sc->element_id) == TORIDRAW_ZONE_ID_NONE )
            ToriDraw_SceneElementRemove(s->app->scene, sc->element_id);
    }
}

static void
region_free_patch(
    struct AppWorldStream* s,
    struct AppWorldRegion* region);

static void
region_forget(
    struct AppWorldStream* s,
    struct AppWorldRegion* region)
{
    if( region->patch )
        region_free_patch(s, region);
    for( int i = 0; i < APP_WORLD_REGIONS_MAX; i++ )
        if( s->regions[i] == region )
            s->regions[i] = NULL;
    WorldRegionReader_End(&region->reader);
    ToriMem_Free(ToriMem_Scene(), region);
}

static void
region_free_rest(
    struct AppWorldStream* s,
    struct AppWorldRegion* region);

/* The zones of a patch that never was the world's: none is shown. */
static void
region_free_patch(
    struct AppWorldStream* s,
    struct AppWorldRegion* region)
{
    struct AppWorldRegion* const patch = region->patch;

    for( int i = 0; patch->world && i < patch->at.side * patch->at.side; i++ )
        if( patch->reader.zones[i] != TORIDRAW_ZONE_ID_NONE &&
            ToriDraw_SceneZoneIsLive(s->app->scene, patch->reader.zones[i]) )
            (void)ToriDraw_SceneZoneFree(s->app->scene, patch->reader.zones[i], INT32_MAX);
    region_free_rest(s, patch);
    region->patch = NULL;
    ToriMem_Free(ToriMem_Scene(), region->plan);
    region->plan = NULL;
}

static void
region_free_rest(
    struct AppWorldStream* s,
    struct AppWorldRegion* region)
{
    if( region->id != WORLD_STREAM_NONE )
        ZoneOwners_Remove(&s->owners, region);
    /* It was in use: once a rebuild, after it. */
    if( region->world )
        WorldBuilder_ReconcileElements(
            app_world_stream_builder(s));
    WorldBuilder_Free(region->builder);
    World_Free(region->world);
    CoopParcel_Free(region->part);
    App_WorldMapAheadFree(&region->map);
    region_unshelve(s, region);
    WorldAsk_Clear(&region->ask);
    ToriMem_Free(ToriMem_Scene(), region->carried);
    ToriMem_Free(ToriMem_Scene(), region->made);
    ToriMem_Free(ToriMem_Scene(), region->begun);
    ToriMem_Free(ToriMem_Scene(), region->owns);
    region->builder = NULL;
    region->world = NULL;
    region->part = NULL;
    region->carried = NULL;
    region->made = NULL;
    region->begun = NULL;
    region->owns = NULL;
    region->gone = true;
    if( region->readers == 0 )
        region_forget(s, region);
}

void
app_world_region_read_by(
    struct AppWorldStream* s,
    WorldStreamId id,
    int place)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);

    region->begun[place] = 1;
    region->readers++;
    ZoneOwners_Begin(&s->owners, region, place);
}

void
app_world_region_not_begun(
    struct AppWorldStream* s,
    WorldStreamId id,
    int place)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);

    assert(region->begun[place]);
    region->begun[place] = 0;
    ZoneOwners_Own(&s->owners, region, place);
}

void
app_world_region_read_done(
    struct AppWorldStream* s,
    WorldStreamId id)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);

    assert(region->readers > 0);
    region->readers--;
    if( region->gone && region->readers == 0 )
        region_forget(s, region);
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
    struct AppWorldStream* s,
    WorldStreamId id,
    uint32_t from,
    uint32_t amount,
    uint32_t total)
{
    struct AppWorldRegion* const region = app_world_region_named(s, id);
    int const places = region->at.side * region->at.side;
    uint32_t const to = from + amount;

    for( int i = region_share(places, from, total); i < region_share(places, to, total); i++ )
        if( ZoneOwners_LetGo(&s->owners, region, i) )
            (void)ToriDraw_SceneZoneFree(s->app->scene, app_world_region_zone(region, i), INT32_MAX);
    if( region->world )
    {
        int const slots = region->world->entities.scenery.count;

        region_free_loose(s, region->world, region_share(slots, from, total), region_share(slots, to, total));
    }
    if( to == total )
        region_free_rest(s, region);
}
