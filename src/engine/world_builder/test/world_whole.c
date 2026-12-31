#include "engine/world_builder/test/world_whole.h"

#include "task/asyncio.h"
#include "task/workers/task_workers.h"
#include "task/kinds/task_world.h"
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
    struct SealedAnswer region_answer;
    struct TaskParcel* region;
    struct WorldRegionReader reader;
    int pending;
    /* The zones being made, and how many a place of this waits for: 1 or 0. */
    struct SealedAnswer zones[AT_ONCE];
    int making[AT_ONCE];
    /* The next place to begin, and to read. */
    int next;
    int read;
};

static struct TaskParcel*
in_parcel(
    void const* in,
    size_t size)
{
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, size);
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    TaskParcel_Write(parcel, at, in, size);
    return parcel;
}

static struct ToriRS_Task*
region_create(struct Task_WorldWhole* self)
{
    static uint64_t windows;
    /* No worker, so nobody asks where the store is. */
    struct CacheLibraryCache const cache = { .profile = TaskCacheProfile_Of(
                                                 CacheProvider_Profile(self->provider)) };
    struct TaskWorldRegionIn in;

    self->window = TASK_KEY_SHELF | (uint64_t)1 << 40 | ++windows;
    in.window = self->window;
    TaskWorkers_Shelve(self->provider->task_workers, self->window, WorldAsk_Parcel(&self->ask, &cache));
    return CreateTask_Sealed(
        self->provider->task_workers,
        TASK_KIND_WORLD_REGION,
        0,
        in_parcel(&in, sizeof(in)),
        &self->region_answer);
}

static void
region_locs(struct Task_WorldWhole* self)
{
    struct TaskWorldRegionOut const* const head =
        TASK_PARCEL_READ_ROOT(self->region, struct TaskWorldRegionOut);
    int32_t const* const locs = TASK_PARCEL_READ_AT(self->region, head->locs, int32_t);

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
    struct TaskWorldRegionOut const* const head =
        TASK_PARCEL_READ_ROOT(self->region, struct TaskWorldRegionOut);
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
        TASK_PARCEL_READ_AT(self->region, head->bytes, void),
        (size_t)head->size);
    places = (size_t)self->reader.side * (size_t)self->reader.side;
    none = ToriMem_Calloc(ToriMem_Scene(), places, sizeof(*none));
    assert(none);
    WorldRegionReader_Read(&self->reader, staged, none, WorldRegionReader_Units(&self->reader));
    WorldBuilder_RegionSwap(self->builder, staged);
    WorldBuilder_ReconcileElements(self->builder);
    WorldBuilder_Free(staged);
    World_Free(world);
    TaskParcel_Free(self->region);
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
        struct TaskWorldZoneIn const in = { .window = self->window, .zone = self->next };

        if( self->reader.zone_first[self->next] < self->reader.zone_first[self->next + 1] )
            Task_Spawn(
                &self->task,
                CreateTask_Sealed(
                    self->provider->task_workers,
                    TASK_KIND_WORLD_ZONE,
                    0,
                    in_parcel(&in, sizeof(in)),
                    &self->zones[self->next % AT_ONCE]),
                &self->making[self->next % AT_ONCE]);
    }
}

static void
zone_read(struct Task_WorldWhole* self)
{
    struct SealedAnswer* const made = &self->zones[self->read % AT_ONCE];
    struct ToriDraw_Scene* const scene = self->builder->scene;
    ToriDraw_ZoneId const zone = self->reader.zones[self->read];
    struct TaskParcel* const part = made->part;
    struct TaskWorldZoneOut const* head;
    struct WorldZoneReader reader;

    if( part )
    {
        made->part = NULL;
        head = TASK_PARCEL_READ_ROOT(part, struct TaskWorldZoneOut);
        WorldZoneReader_Begin(
            &reader, TASK_PARCEL_READ_AT(part, head->bytes, void), (size_t)head->size);
        if( reader.head.models > 0 )
            (void)WorldZoneReader_Read(&reader, self->builder, &self->reader, SIZE_MAX);
        WorldZoneReader_End(&reader);
        TaskParcel_Free(part);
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
    struct ToriRS_Pass* pass)
{
    struct Task_WorldWhole* const self = (struct Task_WorldWhole*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, region_create(self));
    self->region = self->region_answer.part;
    assert(self->region);
    region_locs(self);
    TASK_AWAIT_ASSETS(self, self->pending);
    region_read(self);
    for( self->read = 0; self->read < self->reader.side * self->reader.side; self->read++ )
    {
        zones_start(self);
        TASK_AWAIT_TASKS(self, self->making[self->read % AT_ONCE]);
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
    for( int i = 0; i < AT_ONCE; i++ )
        TaskParcel_Free(self->zones[i].part);
    if( self->window )
        TaskWorkers_Unshelve(self->provider->task_workers, self->window);
    TaskParcel_Free(self->region);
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
    assert(provider->task_workers);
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
