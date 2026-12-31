/*
 * THE WORLDWINDOW TASK: from "this window is wanted" to its last zone, for the big map, an instance
 * and a boat's deck alike. What is next, MapLoading says (maploading/map_loading.h): which zone is
 * made, which is shown, when the map is put in. The Task does it, one request after the other, and
 * when there is none it waits for the oldest answer.
 *
 * It is on no strand, so nobody waits for it, and it changes nothing that is in use: the map that
 * has been made is put in by a Task on the main strand. Until then the old one is drawn.
 *
 * MADE BY SEALED TASKS (mapmaking/world_kind.h), on the background thread if there is one: the
 * region, then the zones, each from a parcel that says which window is wanted, by which rules and
 * varps. So they read, decode, bend and light there; what comes back is read here, in pieces. A few
 * zones are asked for ahead, so that neither thread waits for the other.
 *
 * Another wish for the same view ends it at once (GameCore_CancelMapLoading), with what is being
 * made for it. What it has shown of its zones is the other one's to keep.
 */
#include "configs/configs.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/world_ask.h"
#include "engine/world_builder/world_gather.h"
#include "engine/world_builder/world_paint.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/paint.h"
#include "game/sailing_changes.h"
#include "game/worker_and_library.h"
#include "game/world_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "task/workers/task_workers.h"
#include "telemetry/telemetry.h"
#include "worker/kinds.h"
#include "worldbuilder/region_build.h"
#include "worldbuilder/zone_build.h"

#include <assert.h>
#include <string.h>

/* Asked for at the same time. Without a background thread one: each is a Task that has its turn in
 * every frame. */
#define ZONES_AHEAD 12

/* The models of the old map's zones are freed when the renderer has read that they are gone, which
 * takes a frame or a few. So few entries of others may wait for the same at any time. */
#define ENTRIES_STILL_READ 8

/* About half a millisecond on a phone. */
#define MODELS_DROPPED_AT_ONCE 32

/* Which models of the cache were dropped since the map is whole. */
enum ModelDrops
{
    DROPPED_NONE,
    DROPPED_BUILD_ONLY,
    DROPPED_UNUSED
};

/* The region or a zone, that is being made. */
struct BuildJob
{
    int zone;         /* or WORLD_KIND_REGION */
    int vertex_maker; /* of the vertices that come with it. 0: none do */
    struct ToriRS_Task* task;
    int is_running; /* 1 until it has come */
    struct SealedAnswer answer;
};

struct Task_MapLoading
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    int view;
    struct MapRequest request;         /* that is being done */
    bool has_records;                  /* read ahead, and still in the provider */
    int zone;                          /* that is being read */
    int vertex_maker;                  /* of its vertices */
    uint64_t shelf_id;                 /* the shelf of what they are made of */
    struct BuildJob jobs[ZONES_AHEAD]; /* a ring, for their Tasks write into them */
    int oldest_job;
    int job_count;
    struct RegionBuild* build;
    struct WorldGatherOut gathered; /* MAP_READ_RECORDS */
    /* ---- until it is put in ---- */
    struct PainterMap* painter_map;
    struct WorldZoneFacts* facts;    /* what its zones were made of */
    struct Task_InstallMap* install; /* on the main strand, to put it in. NULL: not there */
    /* ---- after that ---- */
    struct PainterMapZone** built_zones; /* by zone: is being filled, or waits to be shown */
    int zones;
    int drops; /* enum ModelDrops */
    /* ---- for the telemetry: when, by the host's clock ---- */
    uint64_t requested_us;
};

/* ---- the zones of a map that has gone ---- */

struct Task_ReleaseZones
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct PainterMap* painter_map;
    int zone;
};

static enum ToriRS_TaskStep
release_zones_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_ReleaseZones* const self = (struct Task_ReleaseZones*)task;

    PT_BEGIN(&self->pt);
    for( self->zone = 0; self->zone < self->painter_map->side * self->painter_map->side;
         self->zone++ )
    {
        if( self->painter_map->zones[self->zone].group == 0 )
            continue;
        TASK_YIELD_BEFORE(self, LEDGER_FREE, ZONE_TILES);
        Scene_ReleaseGroup(self->core->scene, self->painter_map->zones[self->zone].group);
        self->painter_map->zones[self->zone].group = 0;
    }
    PT_END(&self->pt);
}

/* What is left then goes with Scene. */
static void
release_zones_free(struct ToriRS_Task* task)
{
    PainterMap_Free(((struct Task_ReleaseZones*)task)->painter_map);
    ToriMem_Free(ToriMem_Scene(), task);
}

static struct ToriRS_TaskVTable const k_release_zones = { .step = release_zones_step,
                                                          .free = release_zones_free };

static void
start_releasing_zones(
    struct GameCore* core,
    struct PainterMap* drawn)
{
    struct Task_ReleaseZones* self;

    if( !drawn )
        return;
    PainterMap_FreeGrid(drawn);
    self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_release_zones;
    strcpy(self->task.name, "LetGoZones");
    self->core = core;
    self->painter_map = drawn;
    PT_INIT(&self->pt);
    GameCoreScheduler_StartTask(core->scheduler, &self->task);
}

void
GameCore_ReleaseZones(
    struct GameCore* core,
    int view)
{
    start_releasing_zones(core, core->painter_maps[view]);
    core->painter_maps[view] = NULL;
    MapLoading_ClearZones(&core->map_loading, view);
    ToriMem_Free(ToriMem_Scene(), core->zone_facts[view]);
    core->zone_facts[view] = NULL;
}

void
GameCore_FreePainterMaps(struct GameCore* core)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
    {
        PainterMap_Free(core->painter_maps[view]);
        ToriMem_Free(ToriMem_Scene(), core->zone_facts[view]);
    }
    MapLoading_Reset(&core->map_loading);
    ToriMem_Free(ToriMem_Scene(), core->pending_locs);
}

/* ---- put in ---- */

struct Task_InstallMap
{
    struct ToriRS_Task task;
    struct Task_MapLoading* window;
};

/* Whose zones they were has them no longer. */
static void
move_reused_zones(
    struct Task_MapLoading* self,
    struct PainterMap* old)
{
    struct PainterMap* const drawn = self->painter_map;

    for( int zone = 0; zone < self->zones; zone++ )
    {
        struct PainterMapZone* was;

        if( !MapLoading_IsZoneShown(&self->core->map_loading, self->view, zone) )
            continue;
        was = PainterMap_GetZone(
            old, drawn->base_x + zone % drawn->side, drawn->base_z + zone / drawn->side);
        drawn->zones[zone] = *was;
        was->group = 0;
        was->locs = NULL;
    }
}

static enum ToriRS_TaskStep
install_map_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_MapLoading* const self = ((struct Task_InstallMap*)task)->window;
    struct PainterMap* old;

    (void)pass;
    if( !self )
        return PT_ENDED;
    old = self->core->painter_maps[self->view];
    MapLoading_SetInstalled(&self->core->map_loading, self->view);
    move_reused_zones(self, old);
    GameCore_InstallMap(self->core, self->view, self->build, self->painter_map);
    self->painter_map = NULL;
    ToriMem_Free(ToriMem_Scene(), self->core->zone_facts[self->view]);
    self->core->zone_facts[self->view] = self->facts;
    self->facts = NULL;
    start_releasing_zones(self->core, old);
    return PT_ENDED;
}

static void
install_map_free(struct ToriRS_Task* task)
{
    struct Task_MapLoading* const window = ((struct Task_InstallMap*)task)->window;

    if( window )
        window->install = NULL;
    ToriMem_Free(ToriMem_Scene(), task);
}

static struct ToriRS_TaskVTable const k_install = { .step = install_map_step,
                                                    .free = install_map_free };

/* It is behind the packets that are there already. In a login their step takes many frames
 * (finish_step in step.c), and one of them may drop this window: then the install does nothing. */
static void
post_install_task(struct Task_MapLoading* self)
{
    struct Task_InstallMap* const install = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*install));

    assert(install);
    install->task.vtable = &k_install;
    strcpy(install->task.name, "InstallWindow");
    install->window = self;
    self->install = install;
    Strand_PostTask(self->core->main_strand, &install->task);
}

/* ---- made elsewhere ---- */

static struct BuildJob*
get_job(
    struct Task_MapLoading* self,
    int at)
{
    return &self->jobs[(self->oldest_job + at) % ZONES_AHEAD];
}

static void
start_build_job(
    struct Task_MapLoading* self,
    int zone)
{
    struct WorldKindIn const in = {
        .window = self->shelf_id,
        .zone = zone,
        /* A deck's zones move, and are sent anew with each picture. */
        .vertex_maker = GameCore_HasWorker(self->core) && self->view == WORLDVIEW_ROOT
                            ? self->core->features.renderer.vertex_maker
                            : 0,
    };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(in));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);
    struct BuildJob* const sent = get_job(self, self->job_count++);

    assert(self->job_count <= ZONES_AHEAD);
    TaskParcel_Write(parcel, at, &in, sizeof(in));
    *sent = (struct BuildJob){ .zone = zone, .vertex_maker = in.vertex_maker };
    sent->task = CreateTask_Sealed(
        Background_Workers(self->core->background), KIND_WORLD, 0, parcel, &sent->answer);
    (void)Task_Spawn(&self->task, sent->task, &sent->is_running);
}

/* The oldest, which has come. The caller's. */
static struct TaskParcel*
take_oldest_result(struct Task_MapLoading* self)
{
    struct TaskParcel* const made = get_job(self, 0)->answer.part;

    assert(get_job(self, 0)->is_running == 0);
    /* What the cache has not is left out of it. */
    assert(made);
    self->oldest_job = (self->oldest_job + 1) % ZONES_AHEAD;
    self->job_count--;
    return made;
}

static bool
is_other_map_loading(struct Task_MapLoading const* self)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        if( self->core->map_tasks[view] && view != self->view )
            return true;
    return false;
}

/* What the last maps were made of goes, unless another one is just being made of it. */
static void
trim_caches(struct Task_MapLoading const* self)
{
    if( !is_other_map_loading(self) )
        CacheProvider_TrimDerivedCaches(Configs_Provider(self->core->configs));
}

/* The decoded map squares, and the models over the revision's limit. A zone that still needs one
 * has it read again. */
static void
trim_build_inputs(struct Task_MapLoading const* self)
{
    if( !is_other_map_loading(self) )
        CacheProvider_TrimBuildInputs(Configs_Provider(self->core->configs));
}

/* ToriMem keeps the pages of a build for the next one, some six seconds. That is memory too. */
static void
free_unused_pages(struct GameCore const* core)
{
    if( GameCore_HasRoomForTwoMaps(core) )
        return;
    ToriMem_PagePoolRelease();
    ToriMem_PoolTrim(ToriMem_Worlds(), 0);
}

/* World knows how many sounds a loc has. Which, its type says, which stays. */
static void
set_loc_sounds(struct Task_MapLoading* self)
{
    struct World* const made = RegionBuild_World(self->build);

    for( int i = 0; i < made->area_sound_count; i++ )
    {
        struct World_AreaSound* const sound = &made->area_sounds[i];

        if( sound->sound_id_count > 0 )
            sound->sound_ids = Configs_Loc(self->core->configs, sound->loc_id)->ambient_sound_ids;
    }
}

/* ---- the zones ---- */

/* All of the region is read. */
static void
finish_region(struct Task_MapLoading* self)
{
    int const side = self->painter_map->side;

    set_loc_sounds(self);
    self->facts = ToriMem_Alloc(ToriMem_Scene(), sizeof(*self->facts));
    assert(self->facts);
    *self->facts = *RegionBuild_GetZoneFacts(self->build);
    RegionBuild_FreeMapBytes(self->build);
    free_unused_pages(self->core);
    PainterMap_ClearIds(self->painter_map);
    self->zones = side * side;
    self->built_zones =
        ToriMem_Calloc(ToriMem_Scene(), (size_t)self->zones, sizeof(*self->built_zones));
    assert(self->built_zones);
    MapLoading_SetRegionBuilt(&self->core->map_loading, self->view);
}

/* What the old map had of this zone is drawn in the new one too, each where the same stands. */
static void
reuse_zone_if_same(
    struct Task_MapLoading* self,
    int zone)
{
    struct PainterMap const* const old = self->core->painter_maps[self->view];
    struct WorldZoneFacts const* const of_old = self->core->zone_facts[self->view];
    struct PainterMap* const drawn = self->painter_map;
    int const x = drawn->base_x + zone % drawn->side;
    int const z = drawn->base_z + zone / drawn->side;
    struct PainterMapZone const* const was = old ? PainterMap_GetZone(old, x, z) : NULL;
    int const count = RegionBuild_CountLocs(self->build, zone);
    int at = 0;
    bool same;

    if( !was || !was->group || !RegionBuild_IsSameZone(self->build, of_old, x, z) )
        return;
    same = count == was->loc_count &&
           WorldZoneFacts_Same(of_old, RegionBuild_GetZoneFacts(self->build), x, z);
    for( int i = 0; i < count; i++ )
    {
        uint32_t const name = RegionBuild_GetLocHash(self->build, zone, i);
        int k = at;

        while( k < was->loc_count && was->locs[k].placement_hash != name )
            k++;
        same = same && k < was->loc_count;
        if( k == was->loc_count )
            continue;
        at = k + 1;
        if( was->locs[k].instance )
            PainterMap_SetLocId(
                drawn, RegionBuild_GetLocPoolIndex(self->build, zone, i), was->locs[k].instance);
    }
    PainterMap_SetZoneGround(drawn, zone, was->tiles);
    MapLoading_ReuseZone(&self->core->map_loading, self->view, zone, same);
}

static void
reuse_row_of_zones(struct Task_MapLoading* self)
{
    for( int i = 0; i < self->painter_map->side; i++ )
        reuse_zone_if_same(self, self->request.zone + i);
}

static void
begin_zone(struct Task_MapLoading* self)
{
    struct PainterMap const* const drawn = self->core->painter_maps[self->view];
    struct ToriDraw_Position const corner = {
        .x = (drawn->base_x + self->zone % drawn->side) * 1024,
        .z = (drawn->base_z + self->zone / drawn->side) * 1024,
    };
    int const count = RegionBuild_CountLocs(self->build, self->zone);
    struct PainterMapZone* const made = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*made));

    assert(made);
    self->built_zones[self->zone] = made;
    /* A deck is moved about with its boat, all of it. */
    made->group = self->view == WORLDVIEW_ROOT
                      ? Scene_BeginGroup(self->core->scene, SCENE_GROUP_STATIC, &corner)
                      : Scene_BeginGroup(self->core->scene, SCENE_GROUP_DYNAMIC, NULL);
    made->loc_count = count;
    made->locs = ToriMem_Calloc(ToriMem_Scene(), (size_t)count + 1, sizeof(*made->locs));
    assert(made->locs);
    for( int i = 0; i < count; i++ )
        made->locs[i].placement_hash = RegionBuild_GetLocHash(self->build, self->zone, i);
    RegionBuild_BeginZone(self->build, self->zone, take_oldest_result(self));
    if( self->view == WORLDVIEW_ROOT )
        Scene_SetGroupHash(self->core->scene, made->group, RegionBuild_GetZoneHash(self->build));
}

/* A piece. False: there is no more of it. */
static bool
add_zone_models(struct Task_MapLoading* self)
{
    struct PainterMapZone* const made = self->built_zones[self->zone];
    struct ZoneModel things[ZONE_MODELS_PER_STEP];
    int const count =
        RegionBuild_NextZoneModels(self->build, Scene_GetToriDrawScene(self->core->scene), things);

    for( int i = 0; i < count; i++ )
    {
        int const id =
            Scene_AddToGroup(self->core->scene, made->group, things[i].model, &things[i].place);

        if( things[i].vertices )
            Scene_SetInstanceVertices(
                self->core->scene, id, self->vertex_maker, things[i].vertices);
        if( things[i].loc >= 0 )
            made->locs[things[i].loc].instance = id;
        else
            made->tiles[things[i].tile] = id;
    }
    return count >= 0;
}

/* It is drawn from now on, and what stood in for it goes. */
static void
show_zone(
    struct Task_MapLoading* self,
    int at)
{
    struct GameCore* const core = self->core;
    struct PainterMap* const drawn = core->painter_maps[self->view];
    struct PainterMapZone* const zone = &drawn->zones[at];
    struct PainterMapZone* const made = self->built_zones[at];

    made->shown_cycle = zone->group ? zone->shown_cycle : core->world->cycle + 1;
    for( int i = 0; i < made->loc_count; i++ )
    {
        int const loc = RegionBuild_GetLocPoolIndex(self->build, at, i);
        int const now = PainterMap_GetLocId(drawn, loc);

        /* A packet that came before its zone may have made it a body of its own. */
        if( made->locs[i].instance && (now <= 0 || !(now & WORLD_PAINTER_ENTITY)) )
            PainterMap_SetLocId(drawn, loc, made->locs[i].instance);
    }
    PainterMap_SetZoneGround(drawn, at, made->tiles);
    /* At another edge of a map it may be wanted again. */
    if( zone->group )
        Scene_ReleaseGroup(core->scene, zone->group);
    ToriMem_Free(ToriMem_Scene(), zone->locs);
    *zone = *made;
    ToriMem_Free(ToriMem_Scene(), made);
    self->built_zones[at] = NULL;
    GameCore_ShowAnimatedLocs(core, self->view, self->build, at);
}

/* All of it is up. */
static void
finish_zone(struct Task_MapLoading* self)
{
    MapLoading_SetZoneBuilt(&self->core->map_loading, self->view, self->zone);
    *self->core->zone_facts[self->view] = *RegionBuild_GetZoneFacts(self->build);
    GameCore_InvalidateBoatFootprint(self->core, self->view);
    self->core->picture_dirty = true;
}

/* ---- how long it takes ---- */

/* How long the player waited: for a map to walk on, for the nine zones round him, for all. As v3
 * counts it. */
static uint64_t
now_us(struct GameCore const* core)
{
    return core->config.frame_locked ? 0 : core->host->now_us(core->host->user);
}

static void
log_map_time(
    struct Task_MapLoading const* self,
    char const* what)
{
    if( !TORI_TELEM_ON(REBUILD_TIMING) )
        return;
    TORI_TELEM_LINE(
        REBUILD_TIMING,
        "world_window: tick=%d view=%d %s@%.1f\n",
        self->core->server_tick_count,
        self->view,
        what,
        (double)(now_us(self->core) - self->requested_us) / 1000.0);
}

/* On a deck his tile is one of the deck. */
static struct MapPlayer
get_player_position(struct GameCore const* core)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);

    return player ? (struct MapPlayer){ .view = player->view_placement.home_view,
                                        .x = player->grid_position.x,
                                        .z = player->grid_position.z }
                  : (struct MapPlayer){ .view = -1 };
}

bool
GameCore_IsWorldHidden(struct GameCore const* core)
{
    return MapLoading_IsPlayerAreaPending(
        &core->map_loading, WORLDVIEW_ROOT, get_player_position(core));
}

bool
GameCore_WouldWorldBeHidden(struct GameCore const* core)
{
    return MapLoading_WouldPlayerAreaBePending(
        &core->map_loading, WORLDVIEW_ROOT, get_player_position(core));
}

bool
GameCore_NeedsMapLoadingBox(struct GameCore const* core)
{
    struct WorkSliceRule const* const rule = &core->revision->profile.frame.work_slice;

    return rule->loading_bar && MapLoading_IsPlayerAreaLate(
                                    &core->map_loading,
                                    WORLDVIEW_ROOT,
                                    get_player_position(core),
                                    core->step_count,
                                    rule->near_ms);
}

/* No more than that: a slow disk or network is no fault of the client's (the owner, 2026-12-14). */
void
GameCore_LogSlowMaps(struct GameCore const* core)
{
    struct LateMap late = { .view = -1 };
    char chain[512];

    while( MapLoading_NextLateMap(&core->map_loading, core->step_count, &late) )
    {
        struct Task_MapLoading const* const self =
            (struct Task_MapLoading const*)core->map_tasks[late.view];
        struct BuildJob const* const sent = &self->jobs[self->oldest_job];

        ToriRS_TaskChainFormat(
            self->job_count > 0 && sent->is_running > 0 ? sent->task : &self->task,
            chain,
            sizeof(chain));
        TORIRS_ERR(
            "the map of view %d round zone %d,%d is wanted for %d s and %s; it waits for %s: %s\n",
            late.view,
            late.window.center_x,
            late.window.center_z,
            late.seconds,
            late.is_installed ? "not all of it is there" : "has not come",
            self->job_count == 0              ? "its turn"
            : sent->zone == WORLD_KIND_REGION ? "its region"
                                              : "a zone",
            chain);
    }
}

/* ---- the Task ---- */

static void
start_region_job(struct Task_MapLoading* self)
{
    struct GameCore* const core = self->core;

    self->shelf_id = SHELF_WINDOW(self->request.map);
    TaskWorkers_Shelve(
        Background_Workers(core->background),
        self->shelf_id,
        WorldAsk_Parcel(GameWorld_GetRequestedMap(core->world, self->view), &core->cache));
    start_build_job(self, WORLD_KIND_REGION);
}

/* With no room for two maps there is none for zones that are made ahead. */
static bool
take_loading_request(struct Task_MapLoading* self)
{
    struct GameCore* const core = self->core;
    int const zones_ahead =
        GameCore_HasWorker(core) && GameCore_HasRoomForTwoMaps(core) ? ZONES_AHEAD : 1;

    return MapLoading_NextRequest(
        &core->map_loading, self->view, get_player_position(core), zones_ahead, &self->request);
}

/* All that the map is made from, by the provider: when the old map is gone nothing is waited for
 * but the work itself. Textures are Scene's to load. */
static struct ToriRS_Task*
CreateTask_ReadRecords(struct Task_MapLoading* self)
{
    struct WorldAsk const* const ask = GameWorld_GetRequestedMap(self->core->world, self->view);

    self->gathered.textures_listed = 1;
    return CreateTask_WorldGather(
        Configs_Provider(self->core->configs), ask->squares, ask->square_count, &self->gathered);
}

/* The world is not drawn from here on (MapLoading_IsPlayerAreaPending), so no list may name a model
 * of it, and none is picked. */
static void
forget_previous_models(struct Task_MapLoading* self)
{
    struct GameCore* const core = self->core;

    PainterMap_ClearModelIds(core->painter_maps[self->view]);
    core->picture.world_order = NULL;
    core->picture_dirty = true;
}

static int
count_previous_zones(struct Task_MapLoading const* self)
{
    int const side = self->core->painter_maps[self->view]->side;

    return side * side;
}

static void
free_previous_zone(
    struct Task_MapLoading* self,
    int zone)
{
    struct PainterMapZone* const old = &self->core->painter_maps[self->view]->zones[zone];

    if( old->group )
        Scene_ReleaseGroup(self->core->scene, old->group);
    ToriMem_Free(ToriMem_Scene(), old->locs);
    *old = (struct PainterMapZone){ 0 };
}

static void
free_builder(struct Task_MapLoading* self)
{
    if( self->shelf_id )
        TaskWorkers_Unshelve(Background_Workers(self->core->background), self->shelf_id);
    self->shelf_id = 0;
}

/* The models of the cache that only the map was made from: every loc has its own by now. As v3 at
 * the end of every map. Then, where the revision's low memory mode says so ([lowmem]
 * unload_models), all but those of the uses that it keeps. False: that was all. */
static bool
begin_dropping_models(struct Task_MapLoading* self)
{
    struct ToriRS_LowMem const* const low = &self->core->revision->lowmem;
    struct CacheProvider* const provider = Configs_Provider(self->core->configs);

    if( is_other_map_loading(self) || self->drops == DROPPED_UNUSED )
        return false;
    self->drops++;
    if( self->drops == DROPPED_BUILD_ONLY )
        CacheProvider_DropModelsBegin(provider, CACHE_PROVIDER_DROP_BUILD_ONLY);
    else if( low->unload_models )
        CacheProvider_DropModelsBegin(provider, low->unload_models_keep_use);
    return true;
}

static enum ToriRS_TaskStep
map_loading_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_MapLoading* const self = (struct Task_MapLoading*)task;

    PT_BEGIN(&self->pt);
    for( ;; )
    {
        while( take_loading_request(self) )
        {
            if( self->request.kind == MAP_READ_RECORDS )
            {
                trim_caches(self);
                self->has_records = true;
                TASK_AWAIT_TASK(self, CreateTask_ReadRecords(self));
                WorldGatherOut_Reset(&self->gathered);
                if( GameCore_NeedsPictureBeforeMap(self->core) )
                    TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
                MapLoading_SetRecordsRead(&self->core->map_loading, self->view);
            }
            else if( self->request.kind == MAP_RELEASE_PREVIOUS_ZONES )
            {
                forget_previous_models(self);
                for( self->zone = 0; self->zone < count_previous_zones(self); self->zone++ )
                {
                    TASK_YIELD_BEFORE(self, LEDGER_FREE, ZONE_TILES);
                    free_previous_zone(self, self->zone);
                }
                while( Scene_GetCounts(self->core->scene).deferred_frees > ENTRIES_STILL_READ )
                    TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
            }
            else if( self->request.kind == MAP_BUILD_REGION )
            {
                if( !self->has_records )
                    trim_caches(self);
                start_region_job(self);
            }
            else if( self->request.kind == MAP_COMPARE_ZONES )
            {
                TASK_YIELD_BEFORE(self, LEDGER_PLACE, 1);
                reuse_row_of_zones(self);
            }
            else if( self->request.kind == MAP_INSTALL )
            {
                if( self->view == WORLDVIEW_ROOT && GameCore_NeedsPictureBeforeMap(self->core) )
                    TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
                post_install_task(self);
                while( self->install )
                    TASK_AWAIT_NEXT_FRAME(self, self->core->scheduler);
                RegionBuild_FreePreviousMap(self->build);
                if( !GameCore_HasRoomForTwoMaps(self->core) )
                    trim_build_inputs(self);
                log_map_time(self, "walkable");
            }
            else if( self->request.kind == MAP_BUILD_ZONE )
                start_build_job(self, self->request.zone);
            else if( self->request.kind == MAP_SHOW_ZONE )
                show_zone(self, self->request.zone);
            else
                log_map_time(self, "near");
        }
        if( self->job_count == 0 )
            break;
        TASK_AWAIT_TASKS(self, get_job(self, 0)->is_running);
        self->zone = get_job(self, 0)->zone;
        self->vertex_maker = get_job(self, 0)->vertex_maker;
        if( self->zone == WORLD_KIND_REGION )
        {
            self->build = RegionBuild_New(take_oldest_result(self));
            do
                TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            while( !RegionBuild_Step(self->build) );
            TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            self->painter_map = PainterMap_New(
                RegionBuild_World(self->build), RegionBuild_PainterGrid(self->build));
            do
                TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            while( !PainterMap_ReadStep(self->painter_map) );
            TASK_YIELD_BEFORE(self, LEDGER_PLACE, 1);
            finish_region(self);
        }
        else
        {
            begin_zone(self);
            do
                TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
            while( add_zone_models(self) );
            Scene_EndGroup(self->core->scene, self->built_zones[self->zone]->group);
            Scene_ShowGroup(self->core->scene, self->built_zones[self->zone]->group);
            TASK_AWAIT_TASK(
                self,
                CreateTask_SceneUpload(self->core->scene, self->built_zones[self->zone]->group));
            finish_zone(self);
            free_unused_pages(self->core);
        }
    }
    log_map_time(self, "whole");
    free_builder(self);
    trim_build_inputs(self);
    while( begin_dropping_models(self) )
        do
            TASK_YIELD_BEFORE(self, LEDGER_FREE, MODELS_DROPPED_AT_ONCE);
        while( CacheProvider_DropModelsSome(
                   Configs_Provider(self->core->configs), MODELS_DROPPED_AT_ONCE) > 0 );
    PT_END(&self->pt);
}

static void
free_built_zone(
    struct GameCore* core,
    struct PainterMapZone* made)
{
    if( !made )
        return;
    Scene_ReleaseGroup(core->scene, made->group);
    ToriMem_Free(ToriMem_Scene(), made->locs);
    ToriMem_Free(ToriMem_Scene(), made);
}

static void
map_loading_free(struct ToriRS_Task* task)
{
    struct Task_MapLoading* const self = (struct Task_MapLoading*)task;
    struct GameCoreScheduler* const scheduler = self->core->scheduler;

    if( self->install )
        self->install->window = NULL;
    for( int i = 0; i < self->job_count; i++ )
    {
        struct BuildJob* const sent = get_job(self, i);

        if( sent->is_running > 0 )
            GameCoreScheduler_CancelTask(scheduler, sent->task);
        TaskParcel_Free(sent->answer.part);
    }
    free_builder(self);
    for( int i = 0; self->built_zones && i < self->zones; i++ )
        free_built_zone(self->core, self->built_zones[i]);
    ToriMem_Free(ToriMem_Scene(), self->built_zones);
    RegionBuild_Free(self->build);
    WorldGatherOut_Reset(&self->gathered);
    PainterMap_Free(self->painter_map);
    ToriMem_Free(ToriMem_Scene(), self->facts);
    MapLoading_StopLoading(&self->core->map_loading, self->view);
    self->core->map_tasks[self->view] = NULL;
    ToriMem_Free(ToriMem_Scene(), self);
}

static struct ToriRS_TaskVTable const k_map_loading = { .step = map_loading_step,
                                                        .free = map_loading_free };

struct ToriRS_Task*
CreateTask_MapLoading(
    struct GameCore* core,
    int view)
{
    struct Task_MapLoading* const self = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_map_loading;
    strcpy(self->task.name, "WorldWindow");
    self->core = core;
    self->view = view;
    self->requested_us = now_us(core);
    PT_INIT(&self->pt);
    return &self->task;
}

void
GameCore_CancelMapLoading(
    struct GameCore* core,
    int view)
{
    if( core->map_tasks[view] )
        GameCoreScheduler_CancelTask(core->scheduler, core->map_tasks[view]);
}
