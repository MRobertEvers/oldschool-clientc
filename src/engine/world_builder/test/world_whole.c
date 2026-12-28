#include "engine/world_builder/test/world_whole.h"

#include "asyncio.h"
#include "coop/bridge/coop_bridge.h"
#include "coop/kinds/coop_world.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_wire_parts.h"
#include "mem/torirs_mem.h"
#include "world/world.h"

#include <assert.h>
#include <string.h>

/* Zones being made at once. */
#define AT_ONCE 8

struct Task_WorldWhole
{
    struct ToriRS_Task task;
    struct pt pt;
    struct CacheProvider* provider;
    struct WorldBuilder* builder;
    struct WorldWhole* whole;
    struct WorldAsk ask;
    uint64_t window;
    struct CoopJob region_job;
    struct CoopParcel* region;
    struct WorldRegionReader reader;
    int pending;
    struct CoopJob jobs[AT_ONCE];
    /* The next place to begin, and to read. */
    int next;
    int read;
};

static struct CoopParcel*
in_parcel(
    void const* in,
    size_t size)
{
    struct CoopLayout layout = { 0 };
    CoopOffset const at = CoopLayout_Add(&layout, size);
    struct CoopParcel* const parcel = CoopParcel_New(&layout);

    CoopParcel_Write(parcel, at, in, size);
    return parcel;
}

static void
region_start(struct Task_WorldWhole* self)
{
    static uint64_t windows;
    /* No worker, so nobody asks where the store is. */
    struct CacheLibraryCache const cache = { .profile = CoopProfile_Of(
                                                 CacheProvider_Profile(self->provider)) };
    struct CoopWorldRegionIn in;

    self->window = COOP_KEY_SHELF | (uint64_t)1 << 40 | ++windows;
    in.window = self->window;
    CoopBridge_Shelve(self->provider->coop, self->window, WorldAsk_Parcel(&self->ask, &cache));
    CoopJob_Start(
        self->provider->coop,
        &self->task,
        &self->region_job,
        COOP_KIND_WORLD_REGION,
        0,
        in_parcel(&in, sizeof(in)));
}

static void
region_locs(struct Task_WorldWhole* self)
{
    struct CoopWorldRegionOut const* const head =
        COOP_PARCEL_READ_ROOT(self->region, struct CoopWorldRegionOut);
    int32_t const* const locs = COOP_PARCEL_READ_AT(self->region, head->locs, int32_t);

    self->whole->failed = head->failed;
    for( int i = 0; i < head->loc_count; i++ )
        (void)Assets_Await(
            self->provider->assets,
            AssetKey_Make(ASSET_KIND_CONFIG, locs[i], ASSET_CONFIG_LOC),
            &self->pending);
}

/* Read beside the world there is, and put in its place. */
static void
region_read(struct Task_WorldWhole* self)
{
    struct CoopWorldRegionOut const* const head =
        COOP_PARCEL_READ_ROOT(self->region, struct CoopWorldRegionOut);
    struct ToriDraw_Scene* const scene = self->builder->scene;
    struct World* const world = World_New();
    struct WorldBuilder* const staged =
        WorldBuilder_New(world, self->provider, scene, &self->ask.varps);
    ToriDraw_ZoneId* none;
    size_t places;

    WorldBuilder_SetSceneView(
        staged, self->builder->static_pool / TORIDRAW_SCENE_POOL_VIEW_STRIDE);
    WorldAsk_Rules(&self->ask, staged);
    WorldRegionReader_Begin(
        &self->reader,
        COOP_PARCEL_READ_AT(self->region, head->bytes, void),
        (size_t)head->size);
    places = (size_t)self->reader.side * (size_t)self->reader.side;
    none = ToriMem_Calloc(ToriMem_Scene(), places, sizeof(*none));
    assert(none);
    WorldRegionReader_Read(&self->reader, staged, none, WorldRegionReader_Units(&self->reader));
    WorldBuilder_RegionSwap(self->builder, staged);
    WorldBuilder_ReconcileElements(self->builder);
    WorldBuilder_Free(staged);
    World_Free(world);
    CoopParcel_Free(self->region);
    self->region = NULL;
    /* What stood there before. */
    WorldWhole_Clear(self->whole, scene);
    self->whole->window = WorldAsk_Window(&self->ask);
    memcpy(none, self->reader.zones, places * sizeof(*none));
    self->whole->zones = none;
}

/* Begin what there is room for. */
static void
zones_start(struct Task_WorldWhole* self)
{
    int const places = self->reader.side * self->reader.side;

    for( ; self->next < places && self->next < self->read + AT_ONCE; self->next++ )
    {
        struct CoopWorldZoneIn const in = { .window = self->window, .zone = self->next };

        if( self->reader.zone_first[self->next] < self->reader.zone_first[self->next + 1] )
            CoopJob_Start(
                self->provider->coop,
                &self->task,
                &self->jobs[self->next % AT_ONCE],
                COOP_KIND_WORLD_ZONE,
                0,
                in_parcel(&in, sizeof(in)));
    }
}

static void
zone_read(struct Task_WorldWhole* self)
{
    struct CoopJob* const job = &self->jobs[self->read % AT_ONCE];
    struct ToriDraw_Scene* const scene = self->builder->scene;
    ToriDraw_ZoneId const zone = self->reader.zones[self->read];
    struct CoopParcel* part;
    struct CoopWorldZoneOut const* head;
    struct WorldZoneReader reader;

    if( job->bridge )
    {
        part = CoopJob_TakePart(job);
        assert(part);
        head = COOP_PARCEL_READ_ROOT(part, struct CoopWorldZoneOut);
        WorldZoneReader_Begin(
            &reader, COOP_PARCEL_READ_AT(part, head->bytes, void), (size_t)head->size);
        if( reader.head.models > 0 )
            (void)WorldZoneReader_Read(&reader, self->builder, &self->reader, SIZE_MAX);
        WorldZoneReader_End(&reader);
        CoopParcel_Free(part);
        CoopJob_End(job);
    }
    if( zone != TORIDRAW_ZONE_ID_NONE )
    {
        ToriDraw_SceneZoneLanded(scene, zone, 0);
        ToriDraw_SceneZoneShow(scene, zone, TORIDRAW_ZONE_ID_NONE);
    }
}

static enum ToriRS_TaskStep
Task_WorldWhole_Step(
    struct ToriRS_Task* task,
    struct ToriRS_IOBatch* io)
{
    struct Task_WorldWhole* const self = (struct Task_WorldWhole*)task;

    (void)io;
    PT_BEGIN(&self->pt);
    region_start(self);
    COOP_AWAIT_PART(&self->pt, &self->region_job);
    self->region = CoopJob_TakePart(&self->region_job);
    CoopJob_End(&self->region_job);
    assert(self->region);
    region_locs(self);
    TASK_AWAIT_ASSETS(&self->task, &self->pt, self->pending);
    region_read(self);
    for( self->read = 0; self->read < self->reader.side * self->reader.side; self->read++ )
    {
        zones_start(self);
        while( self->jobs[self->read % AT_ONCE].bridge &&
               !CoopJob_Ready(&self->jobs[self->read % AT_ONCE]) )
            PT_WAIT(&self->pt);
        zone_read(self);
    }
    PT_END(&self->pt);
}

static void
Task_WorldWhole_Free(struct ToriRS_Task* task)
{
    struct Task_WorldWhole* const self = (struct Task_WorldWhole*)task;

    if( self->pending > 0 )
        Assets_Unjoin(self->provider->assets, &self->pending);
    CoopJob_End(&self->region_job);
    for( int i = 0; i < AT_ONCE; i++ )
        CoopJob_End(&self->jobs[i]);
    if( self->window )
        CoopBridge_Unshelve(self->provider->coop, self->window);
    CoopParcel_Free(self->region);
    WorldRegionReader_End(&self->reader);
    WorldAsk_Clear(&self->ask);
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable k_vtable = {
    .step = Task_WorldWhole_Step,
    .free = Task_WorldWhole_Free,
};

struct ToriRS_Task*
CreateTask_WorldWhole(
    struct CacheProvider* provider,
    struct WorldBuilder* builder,
    struct WorldAsk* ask,
    struct WorldWhole* whole)
{
    struct Task_WorldWhole* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    assert(provider);
    assert(provider->coop);
    assert(provider->assets);
    assert(builder);
    assert(whole);
    self->task.vtable = &k_vtable;
    strcpy(self->task.name, "WorldWhole");
    PT_INIT(&self->pt);
    self->provider = provider;
    self->builder = builder;
    self->whole = whole;
    WorldAsk_Move(&self->ask, ask);
    return &self->task;
}

void
WorldWhole_Clear(
    struct WorldWhole* whole,
    struct ToriDraw_Scene* scene)
{
    assert(whole);
    assert(scene);
    for( int i = 0; whole->zones && i < whole->window.side * whole->window.side; i++ )
        if( whole->zones[i] != TORIDRAW_ZONE_ID_NONE )
            (void)ToriDraw_SceneZoneFree(scene, whole->zones[i], INT32_MAX);
    ToriMem_Free(ToriMem_Scene(), whole->zones);
    whole->zones = NULL;
}

struct WorldAsk
WorldWhole_Ask(
    struct WorldBuilder const* builder,
    int const* squares_xz,
    int square_count,
    int zone_x,
    int zone_z,
    int scene_size,
    int32_t const* templates)
{
    struct WorldAsk ask = { 0 };

    assert(builder);
    if( zone_x < 0 )
        WorldAsk_Squares(&ask, squares_xz, square_count);
    else
        WorldAsk_Centre(
            &ask, zone_x, zone_z, scene_size, squares_xz, square_count, templates);
    ask.lowmem = builder->lowmem;
    ask.lowmem_level = builder->lowmem_level;
    ask.loc_occluders_off = builder->loc_occluders_off;
    ask.ground_decor_blocks_inactive = builder->ground_decor_blocks_inactive;
    WorldAsk_TakeVarps(&ask, builder->varp);
    return ask;
}
